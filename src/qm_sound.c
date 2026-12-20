/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_sound.h"

enum {
    OKI_HZ = 1000000,
    OKI_PERIOD = QM_AUDIO_RATE * 132
};

static void oki_data(qm_sound *sound, const uint8_t *samples, uint8_t data)
{
    if (sound->oki_start_pending) {
        sound->oki_start_pending = false;
        if ((data & 0x10u) == 0u || sound->oki_playing)
            return;
        unsigned entry = 8u * sound->oki_sample;
        if (entry > QM_SAMPLE_BYTES - 8)
            return;
        unsigned start = ((unsigned)samples[entry] << 16) |
                         ((unsigned)samples[entry + 1] << 8) | samples[entry + 2];
        unsigned end = ((unsigned)samples[entry + 3] << 16) |
                       ((unsigned)samples[entry + 4] << 8) | samples[entry + 5];
        if (start > end || end >= QM_SAMPLE_BYTES)
            return;
        sound->oki_nibble = 2 * start;
        sound->oki_end = 2 * end + 2;
        sound->oki_signal = -2;
        sound->oki_step = 0;
        sound->oki_playing = true;
        sound->oki_volume = data & 15u;
    } else if ((data & 0x80u) != 0u) {
        sound->oki_sample = data & 0x7fu;
        sound->oki_start_pending = true;
    } else if ((data & 0x08u) != 0u) {
        sound->oki_playing = false;
        sound->oki_signal = 0;
    }
}

static void oki_clock(qm_sound *sound, const uint8_t *samples)
{
    /* floor(16 * 1.1^index), evaluated independently for the 49 steps. */
    static const int step[] = {
        16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
        73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
        253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724,
        796, 876, 963, 1060, 1166, 1282, 1411, 1552
    };
    static const int index_change[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    if (!sound->oki_playing)
        return;
    if (sound->oki_nibble == sound->oki_end) {
        sound->oki_playing = false;
        sound->oki_signal = 0;
        return;
    }
    unsigned byte = samples[sound->oki_nibble / 2];
    unsigned nibble = ((sound->oki_nibble & 1u) != 0u ? byte : byte >> 4) & 15u;
    ++sound->oki_nibble;
    int scale = step[sound->oki_step];
    int delta = scale / 8;
    if ((nibble & 1u) != 0u)
        delta += scale / 4;
    if ((nibble & 2u) != 0u)
        delta += scale / 2;
    if ((nibble & 4u) != 0u)
        delta += scale;
    sound->oki_signal += (nibble & 8u) != 0u ? -delta : delta;
    if (sound->oki_signal < -2048)
        sound->oki_signal = -2048;
    if (sound->oki_signal > 2047)
        sound->oki_signal = 2047;
    sound->oki_step += index_change[nibble & 7u];
    if (sound->oki_step < 0)
        sound->oki_step = 0;
    if (sound->oki_step > 48)
        sound->oki_step = 48;
}

void qm_sound_write_oki(qm_sound *sound, const uint8_t *samples, uint8_t value)
{
    oki_data(sound, samples, value);
}

int32_t qm_sound_sample(qm_sound *sound, const uint8_t *samples)
{
    static const unsigned gain[] = {32, 22, 16, 11, 8, 6, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0};
    sound->oki_clock += OKI_HZ;
    if (sound->oki_clock >= OKI_PERIOD) {
        sound->oki_clock -= OKI_PERIOD;
        oki_clock(sound, samples);
    }
    return sound->oki_signal * (int32_t)gain[sound->oki_volume] / 8;
}
