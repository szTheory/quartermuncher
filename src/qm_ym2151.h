/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_YM2151_H
#define QM_YM2151_H

#include "qm_machine.h"

enum {
    QM_YM2151_REGISTERS = 256,
    QM_YM2151_CHANNELS = 8,
    QM_YM2151_OPERATORS = 4,
    QM_YM2151_NATIVE_HZ = 3579545,
    QM_YM2151_NATIVE_DIVIDER = 64
};

/* Instance-owned OPM device. The tracer decodes the observed register surface
 * into the bounded 256-byte file and synthesizes one integer carrier for a
 * keyed channel. Timers, status, busy and the full operator/envelope model are
 * filled in by later plans; the clock fields are already anchored here so the
 * device never reads host time. */
typedef struct {
    uint8_t regs[QM_YM2151_REGISTERS];
    uint8_t address;
    uint8_t keyed; /* One bit per channel: any operator keyed on. */
    uint32_t phase;
    uint64_t native_index;
    uint64_t busy_until_cycle;
} qm_ym2151;

void qm_ym2151_reset(qm_ym2151 *ym);
/* Write the address port (is_data false) or the data port (is_data true). The
 * current main cycle is carried so the busy deadline can be anchored in the
 * same clock as the bus. */
void qm_ym2151_write(qm_ym2151 *ym, uint8_t value, bool is_data, uint64_t now_main_cycle);
/* Status byte: busy and the two timer flags. Nothing is set until the timer
 * plan programs a source, so a fresh device reads zero. */
uint8_t qm_ym2151_status(const qm_ym2151 *ym, uint64_t now_main_cycle);
/* The level timer interrupt line. Low until a timer plan enables a source. */
bool qm_ym2151_irq(const qm_ym2151 *ym);
/* Advance the device clock to an absolute native-sample index. The bus remains
 * the only audio producer: this brings timer-visible state current. */
void qm_ym2151_sync(qm_ym2151 *ym, uint64_t native_index);
/* Generate one native sample and advance one native index. */
int32_t qm_ym2151_sample(qm_ym2151 *ym);

#endif
