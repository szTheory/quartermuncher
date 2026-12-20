/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_RESAMPLER_H
#define QM_RESAMPLER_H

#include "qm_machine.h"

/* One integer absolute-position resampler value, instantiated once per native
 * source. The OPM default is 3,579,545 / 64 = 55,930.390625 Hz to 48,000 Hz,
 * i.e. 715,909 / 614,400 native samples per output sample; the OKI pair is
 * supplied at runtime (625 / 3960 or 500 / 3960). Both operands are integers
 * and output sample j sits at native position P_j = base_pos + (j - base_index)
 * * step / den, in 1/den units. */
enum {
    QM_RESAMPLE_STEP = 715909,
    QM_RESAMPLE_DEN = 614400
};

typedef struct {
    uint64_t step;       /* Numerator: native steps per output step. */
    uint64_t den;        /* Denominator: the fraction is in 1/den units. */
    uint64_t base_pos;   /* Absolute position at base_index, in 1/den units. */
    uint64_t base_index; /* Output index the anchor refers to. */
} qm_resampler;

/* Set the ratio and anchor the position at output index 0, position 0. */
void qm_resampler_init(qm_resampler *resampler, uint64_t step, uint64_t den);
/* Re-anchor so the position of `index` is exactly where it already was and
 * future indices continue from there under the current step. This is the
 * explicit phase-preserving operation a native rate change uses: the next
 * sample the caller changes is `step`, and no accumulated phase is reset.
 * The position at `index` itself is bit-for-bit unchanged. */
void qm_resampler_anchor(qm_resampler *resampler, uint64_t index);
/* The absolute native-sample position of output sample `index`: the floor
 * index (native[floor(P_j)]) and the fraction of the next native step, in
 * 1/den units. Integer only, no accumulated drift; an index below the anchor
 * defensively reads the anchor position. */
void qm_resampler_position(const qm_resampler *resampler, uint64_t index,
                           uint64_t *native_index, uint32_t *fraction);
/* Two-tap linear interpolation between native[floor(P_j)] (`left`) and
 * native[floor(P_j)+1] (`right`) at the absolute `fraction`, truncating toward
 * zero. */
int32_t qm_resampler_interpolate(int32_t left, int32_t right, uint32_t fraction,
                                 uint64_t den);

#endif
