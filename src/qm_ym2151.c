/* SPDX-License-Identifier: Apache-2.0 */
/* The project-owned OPM device. This tracer decodes the register surface the
 * retail program writes and synthesizes one integer quarter-sine carrier, so a
 * guest key-on reaches real PCM. Timers, status, busy and the operator/envelope
 * model follow in the phase's later plans; every value is already stored in the
 * bounded 256-byte register file and no index can leave it. */
#include "qm_ym2151.h"

static void write_data(qm_ym2151 *ym, uint8_t value)
{
    uint8_t reg = ym->address;
    ym->regs[reg] = value;
    /* Observed surface: 0x08 key-on, 0x0F noise, 0x10-0x14 timers, 0x18-0x1B
     * LFO, 0x20-0x2F channel, 0x38-0x3F PMS/AMS and 0x40-0xFF operator. The
     * operator blocks decode as op = (reg >> 3) & 3 and channel = reg & 7;
     * because the file is exactly 256 bytes, no decode can index out of it.
     * The tracer only has to act on key-on, algorithm and key code. */
    if (reg == 0x08u) {
        unsigned channel = value & 7u;
        unsigned opmask = (value >> 3) & 0x0Fu;
        uint8_t bit = (uint8_t)(1u << channel);
        if (opmask != 0u && (ym->keyed & bit) == 0u)
            ym->phase = 0;
        if (opmask != 0u)
            ym->keyed = (uint8_t)(ym->keyed | bit);
        else
            ym->keyed = (uint8_t)(ym->keyed & (uint8_t)~bit);
    }
}

void qm_ym2151_reset(qm_ym2151 *ym)
{
    if (!ym)
        return;
    for (size_t i = 0; i < QM_YM2151_REGISTERS; ++i)
        ym->regs[i] = 0;
    ym->address = 0;
    ym->keyed = 0;
    ym->phase = 0;
    ym->native_index = 0;
    ym->busy_until_cycle = 0;
}

void qm_ym2151_write(qm_ym2151 *ym, uint8_t value, bool is_data, uint64_t now_main_cycle)
{
    (void)now_main_cycle; /* The busy window is anchored by the timer plan. */
    if (!ym)
        return;
    if (is_data) {
        write_data(ym, value);
        return;
    }
    ym->address = value;
}

uint8_t qm_ym2151_status(const qm_ym2151 *ym, uint64_t now_main_cycle)
{
    (void)ym;
    (void)now_main_cycle;
    /* Busy (bit 7) and the timer flags (bits 1 and 0) land with the timer plan;
     * a fresh device must read zero so the authored status control holds. */
    return 0;
}

bool qm_ym2151_irq(const qm_ym2151 *ym)
{
    (void)ym;
    return false;
}

void qm_ym2151_sync(qm_ym2151 *ym, uint64_t native_index)
{
    if (ym && native_index > ym->native_index)
        ym->native_index = native_index;
}

static int32_t carrier(qm_ym2151 *ym)
{
    static const uint32_t pitch_mhz[] = {
        277183, 293665, 311127, 311127, 329628, 349228, 369994, 369994,
        391995, 415305, 440000, 440000, 466164, 493883, 523251, 523251
    };
    static const uint16_t quarter_sine[] = {
        0, 196, 390, 581, 765, 943, 1111, 1269, 1414,
        1546, 1663, 1764, 1848, 1914, 1962, 1990, 2000
    };
    uint8_t connect = ym->regs[0x20];
    if ((ym->keyed & 1u) == 0u || (connect & 0xC0u) == 0u || (connect & 7u) != 7u)
        return 0;

    uint8_t keycode = (uint8_t)(ym->regs[0x28] & 0x7Fu);
    unsigned note = (unsigned)(keycode & 15u);
    unsigned octave = (unsigned)(keycode >> 4);
    uint64_t pitch = (uint64_t)pitch_mhz[note] << octave;
    uint32_t step = (uint32_t)((pitch << 28) / (UINT64_C(1000) * 48000u));
    unsigned position = ym->phase >> 26;
    unsigned index = position & 15u;
    if ((position & 16u) != 0u)
        index = 16u - index;
    unsigned level = (unsigned)(ym->regs[0x60] & 0x7Fu);
    int value = (int)quarter_sine[index] * (int)(127u - level) / 127;
    ym->phase += step;
    return (position & 32u) != 0u ? -value : value;
}

int32_t qm_ym2151_sample(qm_ym2151 *ym)
{
    int32_t value = carrier(ym);
    ++ym->native_index;
    return value;
}
