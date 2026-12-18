/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_sound.h"

enum {
    MAIN_HZ = 10000000,
    Z80_HZ = 3579545,
    OKI_HZ = 1000000,
    OKI_PERIOD = QM_AUDIO_RATE * 132
};

void qm_sound_command(qm_sound *sound, uint8_t command)
{
    sound->command = command;
}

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

static void z80_write(qm_sound *sound, const uint8_t *samples, unsigned addr)
{
    switch (addr) {
    case 0xf000:
        qm_sound_write_ym(sound, sound->a, false);
        break;
    case 0xf001:
        qm_sound_write_ym(sound, sound->a, true);
        break;
    case 0xf002:
        qm_sound_write_oki(sound, samples, sound->a);
        break;
    default:
        sound->fault_address = (uint16_t)addr;
        sound->fault = true;
        break;
    }
}

static void z80_step(qm_sound *sound, const uint8_t *rom, const uint8_t *samples)
{
    if (sound->z80_halted || sound->fault)
        return;

    if (sound->z80_cycles_left == 0) {
        sound->fault_address = sound->z80_pc;
        sound->opcode = 0;
        if (sound->z80_pc >= QM_SOUND_ROM_BYTES) {
            sound->fault = true;
            return;
        }
        sound->opcode = rom[sound->z80_pc++];
        unsigned operands;
        switch (sound->opcode) {
        case 0x3a: /* LD A,(nn) */
        case 0x32: /* LD (nn),A */
            operands = 2;
            sound->z80_cycles_left = 13;
            break;
        case 0x3e: /* LD A,n */
        case 0x06: /* LD B,n */
        case 0x0e: /* LD C,n */
        case 0x20: /* JR NZ,e */
        case 0x28: /* JR Z,e */
            operands = 1;
            sound->z80_cycles_left =
                (sound->opcode == 0x28 && sound->z80_zero) ||
                (sound->opcode == 0x20 && !sound->z80_zero) ? 12 : 7;
            break;
        case 0x10: /* DJNZ e */
            operands = 1;
            sound->z80_cycles_left = sound->b == 1 ? 8 : 13;
            break;
        case 0x0d: /* DEC C */
        case 0xb7: /* OR A */
        case 0x76: /* HALT */
            operands = 0;
            sound->z80_cycles_left = 4;
            break;
        default:
            sound->fault = true;
            return;
        }
        if (operands > (unsigned)QM_SOUND_ROM_BYTES - sound->z80_pc) {
            sound->fault = true;
            return;
        }
    }
    if (--sound->z80_cycles_left != 0)
        return;
    switch (sound->opcode) {
    case 0x3a:
    case 0x32: {
        unsigned addr = rom[sound->z80_pc] | ((unsigned)rom[sound->z80_pc + 1] << 8);
        sound->z80_pc += 2;
        if (sound->opcode == 0x32)
            z80_write(sound, samples, addr);
        else if (addr == 0xf008)
            sound->a = sound->command;
        else {
            sound->fault_address = (uint16_t)addr;
            sound->fault = true;
        }
        break;
    }
    case 0x3e:
        sound->a = rom[sound->z80_pc++];
        break;
    case 0x06:
        sound->b = rom[sound->z80_pc++];
        break;
    case 0x0e:
        sound->c = rom[sound->z80_pc++];
        break;
    case 0x0d:
        sound->c = (uint8_t)(sound->c - 1u);
        sound->z80_zero = sound->c == 0;
        break;
    case 0x10:
        sound->b = (uint8_t)(sound->b - 1u);
        /* fall through */
    case 0x20:
    case 0x28: {
        unsigned raw = rom[sound->z80_pc++];
        bool jump = sound->opcode == 0x10 ? sound->b != 0 :
            (sound->opcode == 0x28 ? sound->z80_zero : !sound->z80_zero);
        if (jump) {
            int delta = raw < 128 ? (int)raw : (int)raw - 256;
            sound->z80_pc = (uint16_t)((int)sound->z80_pc + delta);
        }
        break;
    }
    case 0xb7:
        sound->z80_zero = sound->a == 0;
        break;
    case 0x76:
        sound->z80_halted = true;
        break;
    default:
        break;
    }
}

uint64_t qm_sound_advance(qm_sound *sound, const uint8_t *rom, const uint8_t *samples,
                          uint64_t cycles)
{
    for (uint64_t i = 0; i < cycles; ++i) {
        sound->z80_clock += Z80_HZ;
        if (sound->z80_clock >= MAIN_HZ) {
            sound->z80_clock -= MAIN_HZ;
            z80_step(sound, rom, samples);
            if (sound->fault)
                return i + 1;
        }
        sound->pcm_clock += QM_AUDIO_RATE;
        if (sound->pcm_clock >= MAIN_HZ) {
            sound->pcm_clock -= MAIN_HZ;
            qm_sound_tick(sound, samples);
        }
    }
    return cycles;
}
