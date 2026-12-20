/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_CPU_H
#define QM_CPU_H

#include "qm_machine.h"

typedef enum {
    QM_BUS_CODE,  /* Instruction and vector fetches. */
    QM_BUS_DATA,  /* Operand accesses. */
    QM_BUS_STACK  /* Exception frames. */
} qm_bus_access;

/* kind is QM_FAULT_NONE on success. address is the failing access. */
typedef struct {
    qm_fault_kind kind;
    uint32_t address;
} qm_bus_fault;

/* size is 1, 2 or 4 bytes. A long data access is two word accesses, high
 * first. Code fetches and stack accesses are even-sized memory ranges. */
typedef struct {
    void *context;
    /* Vector, branch and return targets must lie below this program size. */
    uint32_t code_limit;
    qm_bus_fault (*read)(void *context, qm_bus_access access, uint32_t address,
                         unsigned size, uint32_t *value);
    qm_bus_fault (*write)(void *context, qm_bus_access access, uint32_t address,
                          unsigned size, uint32_t value);
} qm_cpu_bus;

/* The instruction in flight, between decode and finish. */
typedef struct {
    uint8_t operation;
    uint8_t size;                  /* Operand bytes. */
    uint8_t source, source_reg;    /* Effective address mode and register. */
    uint8_t target, target_reg;
    uint8_t words;                 /* Extension words after the opcode. */
    uint8_t condition;
    uint32_t quick;                /* Embedded value, shift count or MOVEM mask. */
} qm_cpu_instruction;

typedef struct {
    uint32_t pc;
    uint32_t data[8];
    uint32_t address[8];
    uint32_t other_sp;             /* USP in supervisor mode, SSP in user mode. */
    uint16_t sr;
    uint16_t opcode;
    /* Completed instructions since reset. A progress witness that cannot be
     * periodic, unlike a frame-boundary PC. */
    uint64_t instructions;
    bool stopped;
    qm_bus_fault fault;            /* Set by the first failed operation. */
    qm_cpu_instruction step;
    qm_cpu_bus bus;
} qm_cpu;

/* Clear the registers and load the reset vectors. The bus is kept. */
bool qm_cpu_reset(qm_cpu *cpu);
/* Decode the instruction at pc and return its cycle cost, or 0 on a fault. */
unsigned qm_cpu_decode(qm_cpu *cpu);
/* Begin an autovectored interrupt and return its cycle cost. */
unsigned qm_cpu_exception(qm_cpu *cpu, unsigned level);
/* Commit the decoded instruction or interrupt. */
void qm_cpu_finish(qm_cpu *cpu);

#endif
