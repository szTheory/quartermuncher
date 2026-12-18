/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_YM2151_H
#define QM_YM2151_H

#include "qm_machine.h"

enum {
    QM_YM2151_REGISTERS = 256,
    QM_YM2151_CHANNELS = 8,
    QM_YM2151_OPERATORS = 4,
    QM_YM2151_NATIVE_HZ = 3579545,
    QM_YM2151_NATIVE_DIVIDER = 64
};

/* One operator's decoded and cached parameters plus its running phase and
 * integer envelope. Every field is fixed-width integer state owned by the
 * device; nothing here is host-layout dependent. */
typedef struct {
    uint32_t phase;     /* 32-bit fraction of one waveform cycle. */
    uint32_t step;      /* Phase increment per native sample. */
    uint16_t tl_gain;   /* Q15 linear gain decoded from TL. */
    uint16_t sustain;   /* Q15 linear level decoded from D1L. */
    uint16_t env;       /* Q15 linear envelope level. */
    uint8_t mul;        /* Frequency multiplier 0..15 (0 is one half). */
    uint8_t dt1;        /* Detune 1, sign in bit 2. */
    uint8_t dt2;        /* Detune 2, 0..3. */
    uint8_t ks;         /* Key scaling 0..3. */
    uint8_t ar;         /* Raw attack rate 0..31. */
    uint8_t d1r;        /* Raw first decay rate 0..31. */
    uint8_t d2r;        /* Raw second decay rate 0..31. */
    uint8_t rr;         /* Raw release rate 0..31. */
    uint8_t d1l;        /* Raw sustain level 0..15. */
    uint8_t ar_rate;    /* Key-scaled attack rate. */
    uint8_t d1r_rate;   /* Key-scaled first decay rate. */
    uint8_t d2r_rate;   /* Key-scaled second decay rate. */
    uint8_t rr_rate;    /* Key-scaled release rate. */
    uint8_t stage;      /* Envelope stage: idle/attack/decay1/decay2/release. */
    bool keyed;         /* Key held: false begins the release stage. */
} qm_ym2151_operator;

/* One channel's algorithm, feedback, pan and key code. */
typedef struct {
    int32_t fb_prev[2]; /* The last two operator-0 outputs, for feedback. */
    uint8_t keycode;    /* Octave in bits 4-6, note in bits 0-3. */
    uint8_t algorithm;  /* 0..7. */
    uint8_t feedback;   /* 0..7. */
    uint8_t pan;        /* Bit 6 left, bit 7 right. */
    uint8_t keyed;      /* Any operator held on this channel. */
} qm_ym2151_channel;

/* Instance-owned OPM device. The bounded 256-byte register file is the only
 * guest-visible state; the cached operator and channel models are derived from
 * it on writes so the native-sample loop never re-decodes a register. */
typedef struct {
    uint8_t regs[QM_YM2151_REGISTERS];
    uint8_t address;
    uint8_t keyed; /* One bit per channel: any operator keyed on. */
    uint32_t phase; /* Retained: the tracer slice's phase, cleared by reset. */
    qm_ym2151_operator ops[QM_YM2151_CHANNELS][QM_YM2151_OPERATORS];
    qm_ym2151_channel channels[QM_YM2151_CHANNELS];
    uint64_t native_index;
    /* Absolute main-cycle deadline: one native sample is 64 master clocks,
     * which rounds to 179 main cycles at 10 MHz against a 3.579545 MHz YM. */
    uint64_t busy_until_cycle;
    /* Timer state. The values are the programmed register fields; the periods
     * are native samples. A timer runs while its 0x14 load bit is high; the
     * expiry flags set status bits 0/1 and the level IRQ while enabled. */
    uint16_t timer_a_value;    /* 10-bit value from 0x10 (high) and 0x11 (low). */
    uint8_t timer_b_value;     /* 8-bit value from 0x12. */
    uint32_t timer_a_period;   /* 1024 - timer A value, native samples. */
    uint32_t timer_b_period;   /* 16 * (256 - timer B value), native samples. */
    uint32_t timer_a_remaining;
    uint32_t timer_b_remaining;
    uint32_t timer_a_expiries;
    uint32_t timer_b_expiries;
    uint8_t timer_mode;        /* The last 0x14 write, for load rising edges. */
    uint8_t timer_enable;      /* bit 0 timer A IRQ, bit 1 timer B IRQ. */
    bool timer_a_running;
    bool timer_b_running;
    bool timer_a_flag;
    bool timer_b_flag;
} qm_ym2151;

void qm_ym2151_reset(qm_ym2151 *ym);
/* Write the address port (is_data false) or the data port (is_data true). The
 * current main cycle is carried so the busy deadline can be anchored in the
 * same clock as the bus. */
void qm_ym2151_write(qm_ym2151 *ym, uint8_t value, bool is_data, uint64_t now_main_cycle);
/* Status byte: bit 7 busy, bit 1 timer B, bit 0 timer A. */
uint8_t qm_ym2151_status(const qm_ym2151 *ym, uint64_t now_main_cycle);
/* The level timer interrupt line: high while an enabled timer flag is set. */
bool qm_ym2151_irq(const qm_ym2151 *ym);
/* Bring timer state current to an absolute native-sample index through the
 * same per-sample advance used by qm_ym2151_sample. Convenience only: the bus
 * produces every native sample through qm_ym2151_sample. */
void qm_ym2151_sync(qm_ym2151 *ym, uint64_t native_index);
/* Generate one native sample and advance one native index. Mono: pan is a
 * declared per-side gain folded into the mono downmix. */
int32_t qm_ym2151_sample(qm_ym2151 *ym);

#endif
