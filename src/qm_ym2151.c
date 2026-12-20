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
 * key fraction 0x30-0x37 is applied as fine tuning and PMS/AMS 0x38-0x3F are
 * stored zeros. Timer A/B, the status byte, the data-write
 * busy window and the level IRQ live here; the bus ORs the YM level into its
 * held Z80 line. No floating point, no sin()/exp(): only static integer
 * tables and fixed-width arithmetic. */
#include "qm_ym2151.h"

#include <string.h>

enum {
    QM_YM_ENV_MAX = 32767,      /* Q15 full envelope level. */
    QM_YM_WAVE_STEPS = 64,      /* Quarter-wave table entries. */
    QM_YM_PITCH_DIVISOR = 55930391, /* mHz per 55,930.390625 Hz native sample. */
    /* One native sample is 64 master clocks: ceil(64 * 10000000 / 3579545) is
     * 179 main cycles. Busy is anchored in main cycles so a data write just
     * before a native boundary still keeps the full window. */
    QM_YM_BUSY_MAIN_CYCLES = 179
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

/* OPM key code to phase increment. The 16-entry table holds the block-4
 * frequencies in milli-Hz: note 10 is 440.000 Hz and code 15 is one octave
 * above code 0. The OPM "gappy" mapping duplicates the semitones at codes 4,
 * 8 and 12 so twelve notes fit sixteen codes; those duplicates are explicit
 * here (note 3 == note 4, note 7 == note 8, note 11 == note 12). Block 0 is
 * four octaves below block 4, so the octave shift is 2^(octave - 4). */
static const uint32_t pitch_mhz[16] = {
    277183, 293665, 311127, 329628, 329628, 349228, 369994, 391995,
    391995, 415305, 440000, 466164, 466164, 493883, 523251, 554366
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

/* Cache the phase increment from key code, key fraction, multiplier and both
 * detunes. */
static void update_step(qm_ym2151 *ym, unsigned channel, unsigned op)
{
    static const int16_t fine[4] = {0, 8, 16, 24};   /* 1/1024 of the step. */
    static const int16_t coarse[4] = {0, 32, 64, 96}; /* 1/1024 of the step. */
    qm_ym2151_operator *o = &ym->ops[channel][op];
    qm_ym2151_channel *c = &ym->channels[channel];
    uint8_t keycode = c->keycode;
    unsigned note = (unsigned)(keycode & 15u);
    unsigned octave = (unsigned)((keycode >> 4) & 7u);
    unsigned mul2 = o->mul == 0u ? 1u : (unsigned)o->mul * 2u;
    /* Block-4 base frequency, then the 6-bit key fraction as fine tuning
     * across the semitone: ymfm's 768-entry phase-step table is linear within
     * each of its 64 steps, so the semitone spans (2^(1/12) - 1). */
    uint64_t pitch = (uint64_t)pitch_mhz[note];
    pitch += pitch * UINT64_C(59463) * (uint64_t)c->kf /
             (UINT64_C(1000000) * 64u);
    /* Block 0 is four octaves below the block-4 table. */
    pitch = octave >= 4u ? pitch << (octave - 4u) : pitch >> (4u - octave);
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
    unsigned mask = 0u;
    mask = (unsigned)((data >> 3) & 0x0Fu); /* mutate: key-on-mask */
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
}

/* 0x10/0x11 form a 10-bit timer A value; 0x12 is the 8-bit timer B value. */
static void write_timer_value(qm_ym2151 *ym, uint8_t reg, uint8_t value)
{
    if (reg == 0x10u) {
        ym->timer_a_value = (uint16_t)(((uint32_t)value << 2) |
                                       ((uint32_t)ym->timer_a_value & 3u));
    } else if (reg == 0x11u) {
        ym->timer_a_value = (uint16_t)((ym->timer_a_value & 0x3FCu) |
                                       ((uint16_t)value & 3u));
    } else if (reg == 0x12u) {
        ym->timer_b_value = value;
    } else {
        return; /* 0x13 is stored and unused. */
    }
    ym->timer_a_period = 1024u - (uint32_t)ym->timer_a_value; /* mutate: timer-period */
    ym->timer_b_period = 16u * (256u - (uint32_t)ym->timer_b_value);
}

/* Register 0x14: load A/B = bits 0/1, enable A/B = bits 2/3, reset A/B =
 * bits 4/5 and CSM = bit 7. A reset bit clears that timer's flag. A load bit
 * starts and reloads its timer on the rising edge only, so the retail
 * 0x1F/0x2F acknowledgement writes keep both timers free-running instead of
 * restarting timer B on every timer A service. A cleared load bit stops it. */
static void write_mode(qm_ym2151 *ym, uint8_t value)
{
    uint8_t previous = ym->timer_mode;
    ym->timer_mode = value;
    ym->timer_enable = (uint8_t)(((value & 0x04u) != 0u ? 1u : 0u) |
                                 ((value & 0x08u) != 0u ? 2u : 0u));
    if ((value & 0x10u) != 0u)
        ym->timer_a_flag = false;
    if ((value & 0x20u) != 0u)
        ym->timer_b_flag = false;

    bool load_a = (value & 0x01u) != 0u;
    bool load_b = (value & 0x02u) != 0u;
    if (load_a && (previous & 0x01u) == 0u) {
        ym->timer_a_remaining = ym->timer_a_period;
        ym->timer_a_running = true;
    } else if (!load_a) {
        ym->timer_a_running = false;
    }
    if (load_b && (previous & 0x02u) == 0u) {
        ym->timer_b_remaining = ym->timer_b_period;
        ym->timer_b_running = true;
    } else if (!load_b) {
        ym->timer_b_running = false;
    }
}

static void write_data(qm_ym2151 *ym, uint8_t value)
{
    uint8_t reg = ym->address;
    ym->regs[reg] = value;
    if (reg == 0x08u) {
        key_on(ym, value);
        return;
    }
    if (reg == 0x14u) {
        write_mode(ym, value);
        return;
    }
    if (reg >= 0x10u && reg <= 0x13u) {
        write_timer_value(ym, reg, value);
        return;
    }
    if (reg < 0x20u) {
        /* 0x0F noise and 0x18-0x1B LFO are bounded file entries, stored and
         * inert on this route. */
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
        /* 0x28-0x2F: octave in bits 6-4, note in bits 3-0. */
        unsigned channel = (unsigned)(reg & 7u);
        ym->channels[channel].keycode = (uint8_t)(value & 0x7Fu);
        for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
            update_rates(ym, channel, op);
            update_step(ym, channel, op);
        }
        return;
    }
    if (reg < 0x38u) {
        /* 0x30-0x37: per-channel key fraction (KF), bits 7-2, 0..63. It is the
         * fine tuning applied over the note's semitone. */
        unsigned channel = (unsigned)(reg & 7u);
        ym->channels[channel].kf = (uint8_t)((value >> 2) & 0x3Fu);
        for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op)
            update_step(ym, channel, op);
        return;
    }
    if (reg < 0x40u) {
        /* 0x38-0x3F: PMS/AMS are stored and inert on this route. */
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
    /* Timer register defaults: value 0 gives 1024 and 4096 native samples. */
    ym->timer_a_period = 1024u;
    ym->timer_b_period = 16u * 256u;
}

void qm_ym2151_write(qm_ym2151 *ym, uint8_t value, bool is_data, uint64_t now_main_cycle)
{
    if (!ym)
        return;
    if (is_data) {
        /* Only a data write marks the chip busy; an address write does not. */
        ym->busy_until_cycle = now_main_cycle + (uint64_t)QM_YM_BUSY_MAIN_CYCLES;
        write_data(ym, value);
        return;
    }
    ym->address = value;
}

uint8_t qm_ym2151_status(const qm_ym2151 *ym, uint64_t now_main_cycle)
{
    if (!ym)
        return 0;
    uint8_t status = 0;
    if (now_main_cycle < ym->busy_until_cycle)
        status = (uint8_t)(status | 0x80u);
    if (ym->timer_b_flag)
        status = (uint8_t)(status | 0x02u);
    if (ym->timer_a_flag)
        status = (uint8_t)(status | 0x01u);
    return status;
}

bool qm_ym2151_irq(const qm_ym2151 *ym)
{
    if (!ym)
        return false;
    bool irq = false;
    irq = ((ym->timer_enable & 1u) != 0u && ym->timer_a_flag) || ((ym->timer_enable & 2u) != 0u && ym->timer_b_flag); /* mutate: irq-level */
    return irq;
}

/* One native-sample advance of the timers. Each timer fires at most once per
 * call and reloads its bounded period, so there is no unbounded catch-up. */
static void advance_timers(qm_ym2151 *ym)
{
    if (ym->timer_a_running && ym->timer_a_remaining > 0u) {
        --ym->timer_a_remaining;
        if (ym->timer_a_remaining == 0u) {
            ym->timer_a_flag = true;
            ++ym->timer_a_expiries;
            ym->timer_a_remaining = ym->timer_a_period;
        }
    }
    if (ym->timer_b_running && ym->timer_b_remaining > 0u) {
        --ym->timer_b_remaining;
        if (ym->timer_b_remaining == 0u) {
            ym->timer_b_flag = true;
            ++ym->timer_b_expiries;
            ym->timer_b_remaining = ym->timer_b_period;
        }
    }
}

void qm_ym2151_sync(qm_ym2151 *ym, uint64_t native_index)
{
    if (!ym)
        return;
    while (ym->native_index < native_index) {
        advance_timers(ym);
        ++ym->native_index;
    }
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
    advance_timers(ym);
    int32_t mix = 0;
    for (unsigned channel = 0; channel < QM_YM2151_CHANNELS; ++channel)
        mix += channel_sample(ym, channel);
    ++ym->native_index;
    return mix / 8;
}
