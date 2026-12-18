/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_RESAMPLER_H
#define QM_RESAMPLER_H

#include "qm_machine.h"

/* The OPM native rate is 3,579,545 / 64 = 55,930.390625 Hz and the output rate
 * is 48,000 Hz, so one output sample is 48,000 x 64 / 3,579,545 = 614,400 /
 * 715,909 native samples. The accumulator counts in units of 1/614400 native
 * sample; every output adds 715909. Both operands are integers. */
enum {
    QM_RESAMPLE_STEP = 715909,
    QM_RESAMPLE_DEN = 614400
};

typedef struct {
    uint64_t phase;
    int32_t prev;
    int32_t current;
} qm_resampler;

typedef struct {
    uint32_t native_advance; /* One or two native samples per output. */
    uint32_t fraction;       /* Remainder in 1/614400 of a native sample. */
} qm_resampler_step;

void qm_resampler_reset(qm_resampler *resampler);
/* Advance one output sample and report the integer native advance and the
 * interpolation fraction. The bus generates natives on the absolute clock; the
 * advance is the declared ratio the tests assert, not a second generator. */
qm_resampler_step qm_resampler_advance(qm_resampler *resampler);
/* Two-tap linear interpolation between the two most recent native samples. */
int32_t qm_resampler_interpolate(const qm_resampler *resampler);

#endif
