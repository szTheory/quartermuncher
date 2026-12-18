/* SPDX-License-Identifier: Apache-2.0 */
/* Integer phase-accumulator resampler from the OPM native rate to 48 kHz.
 * No floating point and no point sampling: the fractional position always
 * weights two distinct native samples. */
#include "qm_resampler.h"

void qm_resampler_reset(qm_resampler *resampler)
{
    if (!resampler)
        return;
    resampler->phase = 0;
    resampler->prev = 0;
    resampler->current = 0;
}

qm_resampler_step qm_resampler_advance(qm_resampler *resampler)
{
    resampler->phase += QM_RESAMPLE_STEP; /* mutate: resampler-phase */
    uint64_t advance = resampler->phase / QM_RESAMPLE_DEN;
    resampler->phase %= QM_RESAMPLE_DEN;
    return (qm_resampler_step){(uint32_t)advance, (uint32_t)resampler->phase};
}

int32_t qm_resampler_interpolate(const qm_resampler *resampler)
{
    int64_t delta = (int64_t)resampler->current - (int64_t)resampler->prev;
    int64_t scaled = delta * (int64_t)resampler->phase / QM_RESAMPLE_DEN;
    return resampler->prev + (int32_t)scaled;
}
