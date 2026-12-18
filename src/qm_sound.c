/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_sound.h"

enum {
    OKI_HZ = 1000000,
    OKI_PERIOD = QM_AUDIO_RATE * 132
};

/* The diagnostic uses channel 0, algorithm 7 and one keyed carrier. */
static void ym_data(qm_sound *sound, uint8_t data)
{
    switch (sound->ym_register) {
    case 0x08:
        if ((data & 7u) == 0u) {
            bool keyed = (data & 0x08u) != 0u;
            if (keyed && !sound->ym_keyed)
                sound->ym_phase = 0;
            sound->ym_keyed = keyed;
        }
        break;
    case 0x20:
        sound->ym_connect = data;
        break;
    case 0x28:
        sound->ym_key_code = data & 0x7fu;
        break;
    case 0x60:
        sound->ym_level = data & 0x7fu;
        break;
    default:
        break;
    }
}

static int ym_carrier(qm_sound *sound)
{
    static const uint32_t pitch_mhz[] = {
        277183, 293665, 311127, 311127, 329628, 349228, 369994, 369994,
        391995, 415305, 440000, 440000, 466164, 493883, 523251, 523251
    };
    static const uint16_t quarter_sine[] = {
        0, 196, 390, 581, 765, 943, 1111, 1269, 1414,
        1546, 1663, 1764, 1848, 1914, 1962, 1990, 2000
    };
    if (!sound->ym_keyed || (sound->ym_connect & 0xc0u) == 0u ||
        (sound->ym_connect & 7u) != 7u)
        return 0;

    unsigned octave = sound->ym_key_code >> 4;
    uint64_t pitch = (uint64_t)pitch_mhz[sound->ym_key_code & 15u] << octave;
    uint32_t phase_step = (uint32_t)((pitch << 28) / (UINT64_C(1000) * QM_AUDIO_RATE));
    unsigned position = sound->ym_phase >> 26;
    unsigned index = position & 15u;
    if ((position & 16u) != 0u)
        index = 16u - index;
    int value = quarter_sine[index] * (127 - sound->ym_level) / 127;
    sound->ym_phase += phase_step;
    return (position & 32u) != 0u ? -value : value;
}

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

void qm_sound_write_ym(qm_sound *sound, uint8_t value, bool is_data)
{
    if (is_data)
        ym_data(sound, value);
    else
        sound->ym_register = value;
}

void qm_sound_write_oki(qm_sound *sound, const uint8_t *samples, uint8_t value)
{
    oki_data(sound, samples, value);
}

void qm_sound_tick(qm_sound *sound, const uint8_t *samples)
{
    static const unsigned gain[] = {32, 22, 16, 11, 8, 6, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0};
    sound->oki_clock += OKI_HZ;
    if (sound->oki_clock >= OKI_PERIOD) {
        sound->oki_clock -= OKI_PERIOD;
        oki_clock(sound, samples);
    }
    int pcm = ym_carrier(sound) + sound->oki_signal * (int)gain[sound->oki_volume] / 8;
    if (sound->pcm_count < QM_FRAME_PCM_CAPACITY)
        sound->pcm[sound->pcm_count++] = (int16_t)pcm;
}
