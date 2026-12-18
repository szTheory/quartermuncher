/* SPDX-License-Identifier: Apache-2.0 */
/* Integer absolute-position resampler from the OPM native rate to 48 kHz.
 * No floating point and no point sampling: output sample j is the two-tap
 * linear interpolation at P_j = j * STEP / DEN, so the emitted PCM is a true
 * 48 kHz resampling of the native stream rather than a rolling pair. */
#include "qm_resampler.h"
#include "qm_ym2151.h" /* The native clock is one fact shared with the device. */

/* The ratio and the clock are one fact: static-assert the reduced fraction
 * still matches the derived 64x-native to 48 kHz ratio. */
_Static_assert(QM_RESAMPLE_STEP * 5u == QM_YM2151_NATIVE_HZ,
               "resampler numerator must be the native rate / 5");
_Static_assert(QM_RESAMPLE_DEN * 5u ==
                   QM_YM2151_NATIVE_DIVIDER * QM_AUDIO_RATE,
               "resampler denominator must be the divider * output rate / 5");

void qm_resampler_position(uint64_t index, uint64_t *native_index, uint32_t *fraction)
{
    uint64_t position = 0;
    position += index * (uint64_t)QM_RESAMPLE_STEP; /* mutate: resampler-phase */
    *native_index = position / (uint64_t)QM_RESAMPLE_DEN;
    *fraction = (uint32_t)(position % (uint64_t)QM_RESAMPLE_DEN);
}

int32_t qm_resampler_interpolate(int32_t left, int32_t right, uint32_t fraction)
{
    int64_t delta = (int64_t)right - (int64_t)left;
    int64_t scaled = delta * (int64_t)fraction / (int64_t)QM_RESAMPLE_DEN;
    return left + (int32_t)scaled;
}
