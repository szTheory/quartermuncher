/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_RESAMPLER_H
#define QM_RESAMPLER_H

#include "qm_machine.h"

/* The OPM native rate is 3,579,545 / 64 = 55,930.390625 Hz and the output rate
 * is 48,000 Hz, so one output sample spans 3,579,545 / (64 x 48,000) =
 * 715,909 / 614,400 native samples. The step is expressed as STEP/DEN in both
 * terms; both operands are integers, and output sample j sits at native
 * position P_j = j * STEP / DEN. */
enum {
    QM_RESAMPLE_STEP = 715909,
    QM_RESAMPLE_DEN = 614400
};

/* The absolute native-sample position of output sample `index`: the floor
 * index (native[floor(P_j)]) and the fraction of the next native step, in
 * 1/QM_RESAMPLE_DEN units. Integer only, no accumulated drift. */
void qm_resampler_position(uint64_t index, uint64_t *native_index, uint32_t *fraction);
/* Two-tap linear interpolation between native[floor(P_j)] (`left`) and
 * native[floor(P_j)+1] (`right`) at the absolute `fraction`. */
int32_t qm_resampler_interpolate(int32_t left, int32_t right, uint32_t fraction);

#endif
