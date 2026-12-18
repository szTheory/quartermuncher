/* SPDX-License-Identifier: Apache-2.0 */
/* The project-owned OPM device. It decodes the register surface the retail
 * program writes into the bounded 256-byte file, caches each operator's
 * decoded parameters on the register write, and synthesizes eight channels of
 * four integer FM operators with an integer ADSR envelope, all eight
 * algorithms, feedback and pan.
 *
 * Declared model, not a timbre-exact clone: the algorithm connection table,
 * the rate steps, the key scaling and the busy/noise/LFO handling are project
 * choices bounded to the observed retail route. LFO 0x18-0x1B and noise 0x0F
 * are stored and inert here because the retail program never enables them;
 * PMS/AMS 0x38-0x3F are stored zeros. Timers, status and the level IRQ land in
 * the timer plan. No floating point, no sin()/exp(): only static integer
 * tables and fixed-width arithmetic. */
#include "qm_ym2151.h"

#include <string.h>

enum {
    QM_YM_ENV_MAX = 32767,      /* Q15 full envelope level. */
    QM_YM_WAVE_STEPS = 64,      /* Quarter-wave table entries. */
    QM_YM_PITCH_DIVISOR = 55930391 /* mHz per 55,930.390625 Hz native sample. */
};

/* Envelope stages. */
enum {
    STAGE_IDLE = 0,
    STAGE_ATTACK = 1,
    STAGE_DECAY1 = 2,
    STAGE_DECAY2 = 3,
    STAGE_RELEASE = 4
};

/* Quarter sine, Q15, 64 steps per quarter (a 256-step waveform). */
static const uint16_t sine_table[QM_YM_WAVE_STEPS + 1] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739,
    9512, 10278, 11039, 11793, 12539, 13279, 14010, 14732, 15446, 16151,
    16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683,
    28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113,
    31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678,
    32728, 32757, 32767
};

/* TL is 0.75 dB per step: a Q15 linear gain per 7-bit value. */
static const uint16_t tl_table[128] = {
    32767, 30056, 27570, 25289, 23197, 21278, 19518, 17903, 16422, 15064,
    13818, 12675, 11626, 10664, 9782, 8973, 8231, 7550, 6925, 6352, 5827,
    5345, 4903, 4497, 4125, 3784, 3471, 3184, 2920, 2679, 2457, 2254, 2067,
    1896, 1740, 1596, 1464, 1343, 1232, 1130, 1036, 950, 872, 800, 734, 673,
    617, 566, 519, 476, 437, 401, 368, 337, 309, 284, 260, 239, 219, 201, 184,
    169, 155, 142, 130, 120, 110, 101, 92, 85, 78, 71, 65, 60, 55, 50, 46, 42,
    39, 36, 33, 30, 28, 25, 23, 21, 20, 18, 16, 15, 14, 13, 12, 11, 10, 9, 8,
    8, 7, 6, 6, 5, 5, 4, 4, 4, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1
};

/* D1L is 3 dB per step: a Q15 linear sustain level per 4-bit value. */
static const uint16_t d1l_table[16] = {
    32767, 23197, 16422, 11626, 8231, 5827, 4125, 2920, 2067, 1464, 1036, 734,
    519, 368, 260, 184
};

/* Declared OPM connection model: for each algorithm and operator, the bitmask
 * of operator outputs that phase-modulate it. Feedback into operator 0 is
 * added separately. */
static const uint8_t algorithm_mods[8][4] = {
    {0, 1, 2, 4}, /* 0: 1 -> 2 -> 3 -> 4 */
    {0, 0, 3, 4}, /* 1: (1 + 2) -> 3 -> 4 */
    {0, 0, 2, 5}, /* 2: 1 -> 4, 2 -> 3 -> 4 */
    {0, 0, 1, 2}, /* 3: 1 -> 3, 2 -> 4 */
    {0, 0, 1, 6}, /* 4: 1 -> 3, 1 + 3 -> 4 plus 2 */
    {0, 0, 1, 1}, /* 5: 1 -> 3, 1 -> 4 */
    {0, 0, 3, 1}, /* 6: 1 -> 3, 1 + 2 -> 4 */
    {0, 0, 0, 0}  /* 7: four parallel carriers */
};

/* Declared carrier mask per algorithm (bit n is operator n's output). */
static const uint8_t algorithm_carriers[8] = {
    0x08u, 0x08u, 0x0Cu, 0x0Cu, 0x0Eu, 0x0Eu, 0x0Eu, 0x0Fu
};

/* Key-code pitch in milli-Hz for one octave; octave shifts the value. */
static const uint32_t pitch_mhz[16] = {
    277183, 293665, 311127, 311127, 329628, 349228, 369994, 369994,
    391995, 415305, 440000, 440000, 466164, 493883, 523251, 523251
};

/* One quarter-wave table lookup plus the other three quadrants. */
static int32_t waveform(uint32_t phase)
{
    unsigned position = (unsigned)((phase >> 24) & 0xFFu);
    unsigned index = position & 63u;
    if ((position & 64u) != 0u)
        index = 64u - index;
    int32_t value = (int32_t)sine_table[index];
    return (position & 128u) != 0u ? -value : value;
}

/* Envelope rate 0..31 to a per-sample increment. Rate 0 holds; 31 is fastest. */
static uint16_t rate_step(uint8_t rate)
{
    if (rate == 0u)
        return 0u;
    return (uint16_t)(1u << (rate >> 2));
}

/* Key scaling: a small rate offset from the octave and note. */
static uint8_t scale_rate(uint8_t rate, uint8_t ks, uint8_t keycode)
{
    unsigned term = (unsigned)ks *
                    ((unsigned)(keycode >> 4) + (unsigned)(keycode & 15u)) / 8u;
    unsigned scaled = (unsigned)rate + term;
    if (scaled > 31u)
        scaled = 31u;
    return (uint8_t)scaled;
}

static void update_rates(qm_ym2151 *ym, unsigned channel, unsigned op)
{
    qm_ym2151_operator *o = &ym->ops[channel][op];
    uint8_t keycode = ym->channels[channel].keycode;
    /* RR is a 4-bit field but its fastest setting is a very short release, so
     * it is scaled into the same 5-bit rate space as the other rates. */
    unsigned rr = (unsigned)o->rr * 2u;
    if (rr > 31u)
        rr = 31u;
    o->ar_rate = scale_rate(o->ar, o->ks, keycode);
    o->d1r_rate = scale_rate(o->d1r, o->ks, keycode);
    o->d2r_rate = scale_rate(o->d2r, o->ks, keycode);
    o->rr_rate = scale_rate((uint8_t)rr, o->ks, keycode);
}

/* Cache the phase increment from key code, multiplier and both detunes. */
static void update_step(qm_ym2151 *ym, unsigned channel, unsigned op)
{
    static const int16_t fine[4] = {0, 8, 16, 24};   /* 1/1024 of the step. */
    static const int16_t coarse[4] = {0, 32, 64, 96}; /* 1/1024 of the step. */
    qm_ym2151_operator *o = &ym->ops[channel][op];
    uint8_t keycode = ym->channels[channel].keycode;
    unsigned note = (unsigned)(keycode & 15u);
    unsigned octave = (unsigned)(keycode >> 4);
    unsigned mul2 = o->mul == 0u ? 1u : (unsigned)o->mul * 2u;
    uint64_t pitch = (uint64_t)pitch_mhz[note] << octave;
    uint64_t scaled = pitch * mul2 / 2u;
    int32_t detune = fine[o->dt1 & 3u];
    if ((o->dt1 & 4u) != 0u)
        detune = -detune;
    detune += coarse[o->dt2 & 3u];
    /* Phase is one 32-bit turn per waveform cycle, so the per-sample increment
     * is pitch / native rate * 2^32. */
    uint64_t step = scaled * (uint64_t)(1024 + detune) / 1024u;
    step = step * UINT64_C(4294967296) / QM_YM_PITCH_DIVISOR;
    o->step = (uint32_t)step;
}

/* Key-on masks the channel and operator bits before touching the array. */
static void key_on(qm_ym2151 *ym, uint8_t data)
{
    unsigned channel = (unsigned)(data & 7u);
    unsigned mask = (unsigned)((data >> 3) & 0x0Fu);
    qm_ym2151_channel *c = &ym->channels[channel];
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
        qm_ym2151_operator *o = &ym->ops[channel][op];
        bool on = (mask & (1u << op)) != 0u;
        if (on) {
            o->keyed = true;
            o->phase = 0;
            o->env = 0;
            o->stage = STAGE_ATTACK;
        } else if (o->keyed) {
            o->keyed = false;
            o->stage = STAGE_RELEASE;
        }
    }
    c->keyed = mask != 0u ? 1u : 0u;
    if (mask != 0u)
        ym->keyed = (uint8_t)(ym->keyed | (uint8_t)(1u << channel));
    else
        ym->keyed = (uint8_t)(ym->keyed & (uint8_t)~(1u << channel));
}

static void write_data(qm_ym2151 *ym, uint8_t value)
{
    uint8_t reg = ym->address;
    ym->regs[reg] = value;
    if (reg == 0x08u) {
        key_on(ym, value);
        return;
    }
    if (reg < 0x20u) {
        /* 0x0F noise, 0x10-0x14 timers and 0x18-0x1B LFO are bounded file
         * entries. Noise and LFO are inert on this route; the timer plan owns
         * 0x10-0x14 and the busy flag. */
        return;
    }
    if (reg < 0x28u) {
        unsigned channel = (unsigned)(reg & 7u);
        qm_ym2151_channel *c = &ym->channels[channel];
        c->algorithm = (uint8_t)(value & 7u);
        c->feedback = (uint8_t)((value >> 3) & 7u);
        c->pan = (uint8_t)(value & 0xC0u);
        return;
    }
    if (reg < 0x30u) {
        unsigned channel = (unsigned)(reg & 7u);
        ym->channels[channel].keycode = (uint8_t)(value & 0x7Fu);
        for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
            update_rates(ym, channel, op);
            update_step(ym, channel, op);
        }
        return;
    }
    if (reg < 0x40u) {
        /* 0x30-0x3F: DT/AMS/PMS are stored; PMS/AMS are inert zeros here. */
        return;
    }
    {
        unsigned channel = (unsigned)(reg & 7u);
        unsigned op = (unsigned)((reg >> 3) & 3u);
        unsigned block = (unsigned)((reg >> 5) & 7u);
        qm_ym2151_operator *o = &ym->ops[channel][op];
        switch (block) {
        case 2: /* 0x40-0x5F: DT1 / MUL. */
            o->dt1 = (uint8_t)((value >> 4) & 7u);
            o->mul = (uint8_t)(value & 15u);
            update_step(ym, channel, op);
            break;
        case 3: /* 0x60-0x7F: TL. */
            o->tl_gain = tl_table[value & 0x7Fu];
            break;
        case 4: /* 0x80-0x9F: KS / AR. AR 0 is no attack and stays silent. */
            o->ks = (uint8_t)((value >> 6) & 3u);
            o->ar = (uint8_t)(value & 31u);
            update_rates(ym, channel, op);
            break;
        case 5: /* 0xA0-0xBF: AMS / D1R. AMS is stored and inert. */
            o->d1r = (uint8_t)(value & 31u);
            update_rates(ym, channel, op);
            break;
        case 6: /* 0xC0-0xDF: DT2 / D2R. */
            o->dt2 = (uint8_t)((value >> 6) & 3u);
            o->d2r = (uint8_t)(value & 31u);
            update_rates(ym, channel, op);
            update_step(ym, channel, op);
            break;
        default: /* 0xE0-0xFF: D1L / RR. */
            o->d1l = (uint8_t)((value >> 4) & 15u);
            o->rr = (uint8_t)(value & 15u);
            o->sustain = d1l_table[o->d1l];
            update_rates(ym, channel, op);
            break;
        }
    }
}

void qm_ym2151_reset(qm_ym2151 *ym)
{
    if (!ym)
        return;
    memset(ym, 0, sizeof(*ym));
    for (unsigned channel = 0; channel < QM_YM2151_CHANNELS; ++channel)
        for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
            /* Register defaults: TL 0 is full gain and D1L 0 is 0 dB. */
            ym->ops[channel][op].tl_gain = 32767u;
            ym->ops[channel][op].sustain = d1l_table[0];
        }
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

static void envelope_step(qm_ym2151_operator *o)
{
    uint16_t step;
    unsigned level;
    switch (o->stage) {
    case STAGE_ATTACK:
        step = rate_step(o->ar_rate);
        if (step == 0u)
            return;
        level = (unsigned)o->env + step;
        if (level >= QM_YM_ENV_MAX) {
            o->env = QM_YM_ENV_MAX;
            o->stage = STAGE_DECAY1;
        } else {
            o->env = (uint16_t)level;
        }
        break;
    case STAGE_DECAY1:
        step = rate_step(o->d1r_rate);
        if (step == 0u)
            return;
        if (o->env <= o->sustain) {
            o->env = o->sustain;
            o->stage = STAGE_DECAY2;
            break;
        }
        level = (unsigned)o->env - step;
        if (level <= o->sustain) {
            o->env = o->sustain;
            o->stage = STAGE_DECAY2;
        } else {
            o->env = (uint16_t)level;
        }
        break;
    case STAGE_DECAY2:
        step = rate_step(o->d2r_rate);
        if (step == 0u)
            return;
        if (o->env <= step) {
            o->env = 0;
            o->stage = STAGE_IDLE;
        } else {
            o->env = (uint16_t)(o->env - step);
        }
        break;
    case STAGE_RELEASE:
        step = rate_step(o->rr_rate);
        if (step == 0u)
            return;
        if (o->env <= step) {
            o->env = 0;
            o->stage = STAGE_IDLE;
        } else {
            o->env = (uint16_t)(o->env - step);
        }
        break;
    default:
        break;
    }
}

/* One channel's carrier sum. Operators with a silent envelope are skipped
 * entirely, so an idle or released channel costs no oscillator work. */
static int32_t channel_sample(qm_ym2151 *ym, unsigned channel)
{
    qm_ym2151_channel *c = &ym->channels[channel];
    bool active = c->keyed != 0u;
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op)
        if (ym->ops[channel][op].env != 0u)
            active = true;
    if (!active)
        return 0;

    uint8_t algorithm = (uint8_t)(c->algorithm & 7u);
    int32_t out[4] = {0, 0, 0, 0};
    int32_t feedback = 0;
    if (c->feedback != 0u) {
        feedback = (c->fb_prev[0] + c->fb_prev[1]) / 2;
        feedback = feedback * (int32_t)c->feedback / 8;
    }
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
        qm_ym2151_operator *o = &ym->ops[channel][op];
        envelope_step(o);
        if (o->env == 0u)
            continue;
        uint32_t gain = ((uint32_t)o->env * (uint32_t)o->tl_gain) >> 15;
        if (gain == 0u)
            continue;
        uint8_t mask = algorithm_mods[algorithm][op];
        int32_t mod = 0;
        for (unsigned src = 0; src < QM_YM2151_OPERATORS; ++src)
            if ((mask & (1u << src)) != 0u)
                mod += out[src];
        if (op == 0u)
            mod += feedback;
        uint32_t shift = ((uint32_t)(int32_t)(mod / 64)) << 24;
        int32_t wave = waveform(o->phase + shift);
        o->phase += o->step;
        out[op] = (int32_t)(((int32_t)wave * (int32_t)gain) / 32768);
    }
    int32_t sum = 0;
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op)
        if ((algorithm_carriers[algorithm] & (1u << op)) != 0u)
            sum += out[op];
    /* Declared pan: the mono downmix of the two declared side gains. Both
     * sides carry full gain, one side half, neither side silence. */
    unsigned sides = 0;
    if ((c->pan & 0x40u) != 0u)
        ++sides;
    if ((c->pan & 0x80u) != 0u)
        ++sides;
    sum = sides == 0u ? 0 : sides == 1u ? sum / 2 : sum;
    c->fb_prev[0] = c->fb_prev[1];
    c->fb_prev[1] = out[0];
    return sum;
}

int32_t qm_ym2151_sample(qm_ym2151 *ym)
{
    if (!ym)
        return 0;
    int32_t mix = 0;
    for (unsigned channel = 0; channel < QM_YM2151_CHANNELS; ++channel)
        mix += channel_sample(ym, channel);
    ++ym->native_index;
    return mix / 8;
}
