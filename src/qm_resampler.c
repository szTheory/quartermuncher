/* SPDX-License-Identifier: Apache-2.0 */
/* Integer absolute-position resampler shared by every native source. No
 * floating point and no point sampling: output sample j is the two-tap linear
 * interpolation at P_j = base_pos + (j - base_index) * step / den, so the
 * emitted PCM is a true resampling of the native stream rather than a rolling
 * pair. The ratio is a runtime value, so the YM and OKI sources instantiate the
 * same algorithm at different steps. */
#include "qm_resampler.h"

void qm_resampler_init(qm_resampler *resampler, uint64_t step, uint64_t den)
{
    if (!resampler)
        return;
    resampler->step = step;
    resampler->den = den;
    resampler->base_pos = 0;
    resampler->base_index = 0;
}

/* Anchor at `index` without disturbing the position there: base_pos becomes the
 * exact position that index already had, so P_index is unchanged and every
 * later index continues from it. The caller may then change `step` alone (a
 * native rate change) with no phase jump and no accumulated catch-up. */
void qm_resampler_anchor(qm_resampler *resampler, uint64_t index)
{
    if (!resampler)
        return;
    uint64_t native_index = 0;
    uint32_t fraction = 0;
    qm_resampler_position(resampler, index, &native_index, &fraction);
    resampler->base_pos =
        native_index * resampler->den + (uint64_t)fraction; /* mutate: resampler-anchor */
    resampler->base_index = index;
}

void qm_resampler_position(const qm_resampler *resampler, uint64_t index,
                           uint64_t *native_index, uint32_t *fraction)
{
    uint64_t position = resampler->base_pos;
    if (index >= resampler->base_index)
        position += (index - resampler->base_index) * resampler->step; /* mutate: resampler-phase */
    *native_index = position / resampler->den;
    *fraction = (uint32_t)(position % resampler->den);
}

int32_t qm_resampler_interpolate(int32_t left, int32_t right, uint32_t fraction,
                                 uint64_t den)
{
    int64_t delta = (int64_t)right - (int64_t)left;
    int64_t scaled = delta * (int64_t)fraction / (int64_t)den;
    return left + (int32_t)scaled;
}
