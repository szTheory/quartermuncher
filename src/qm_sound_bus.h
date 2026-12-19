/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_SOUND_BUS_H
#define QM_SOUND_BUS_H

#include "qm_machine.h"
#include "qm_resampler.h"
#include "qm_sound.h"
#include "qm_ym2151.h"

enum {
    QM_SOUND_RAM_BYTES = 0x800,
    QM_SOUND_MAIN_HZ = 10000000,
    /* The Z80 and the OPM share the 3.579545 MHz master clock; the device
     * header owns that fact and the bus derives both rates from it. */
    QM_SOUND_Z80_HZ = QM_YM2151_NATIVE_HZ,
    QM_SOUND_AUDIO_RATE = QM_AUDIO_RATE,
    QM_SOUND_IRQ_ACCEPT_TSTATES = 13,
    QM_SOUND_YM_HZ = QM_YM2151_NATIVE_HZ,
    QM_SOUND_YM_DIVIDER = QM_YM2151_NATIVE_DIVIDER,
    QM_SOUND_PCM_RING = 1024,
    /* The probe folds the first 256 YM address/data writes into one order key. */
    QM_SOUND_YM_ORDER_WRITES = 256,
    /* The OKI 1 MHz master is the main 10 MHz divided by 10, then divided by
     * 132 (pin 7 high) or 165 (pin 7 low). */
    QM_SOUND_OKI_MAIN_DIVIDER = 10,
    QM_SOUND_OKI_DIVISOR_PIN7_HIGH = 132,
    QM_SOUND_OKI_DIVISOR_PIN7_LOW = 165,
    /* The OKI ratios as exact reduced fractions of the 48 kHz output:
     * (1,000,000 / 132) / 48,000 = 125/792 = 625/3960, and
     * (1,000,000 / 165) / 48,000 = 125/990 = 500/3960. Only the step changes
     * on a pin-7 write; the denominator is fixed. */
    QM_SOUND_OKI_RESAMPLE_DEN = 3960,
    QM_SOUND_OKI_STEP_PIN7_HIGH = 625,
    QM_SOUND_OKI_STEP_PIN7_LOW = 500,
    /* Declared mono gains in Q15 (YM 0.70, OKI 0.30, mirroring MAME's 0.35 per
     * side plus 0.30 mono route relationship). */
    QM_SOUND_YM_GAIN_Q15 = 22938,
    QM_SOUND_OKI_GAIN_Q15 = 9830,
    /* Retail-only output gain, applied once to the four-voice mix sum before
     * the one int16 clamp. Unity is the default and the authored paths' exact
     * identity. The retail value is round(10^(11.375/20) * 32768), the midpoint
     * of the measured Phase 29 peak and RMS deltas. */
    QM_SOUND_GAIN_UNITY_Q15 = 32768,
    QM_SOUND_RETAIL_GAIN_Q15 = 121395,
    /* The OKI command order fold covers the first 256 command bytes. */
    QM_SOUND_OKI_ORDER_WRITES = 256,
    /* Sustained clipping is no more than this many consecutive clamped samples. */
    QM_SOUND_CLIP_RUN_LIMIT = 4
};

/* The bus owns two OKI paths behind this explicit selector. Authored fixtures
 * keep the legacy single-voice qm_sound witness at HEAD; the new four-voice
 * authored control and all retail content decode through qm_oki. */
typedef enum {
    QM_SOUND_OKI_BACKEND_AUTHORED = 0,
    QM_SOUND_OKI_BACKEND_FOUR_VOICE = 1
} qm_sound_oki_backend;

/* Instance-owned decode and Z80 core. The vendored core type stays opaque so
 * the third-party header never reaches a project header or test include path. */
typedef struct qm_sound_bus qm_sound_bus;
struct z80;

/* By-value snapshot of plain integers. Diagnostics only: the guest never reads
 * it back and no run result depends on it. */
typedef struct {
    uint16_t pc, sp, af, bc, de, hl, ix, iy;
    uint64_t tstates;
    uint64_t deficit_max;
    uint32_t holes_read, holes_write;
    uint32_t ym_writes, oki_writes, device_writes;
    /* YM timer and status activity. ym_writes counts every YM address and data
     * write; ym_order folds the first QM_SOUND_YM_ORDER_WRITES pairs. */
    uint32_t ym_timer_a, ym_timer_b;
    uint32_t ym_clear_a, ym_clear_b, ym_status_reads;
    uint32_t ym_a_frame, ym_b_frame;
    uint64_t ym_order;
    /* Status byte observed at the snapshot cycle (busy/timer bits). */
    uint8_t ym_status;
    /* Four-voice OKI activity. The authored backend reports zeros, matching its
     * zero-valued bus read. */
    uint32_t oki_status_reads;
    uint32_t oki_invalids;
    uint32_t oki_first_cmd_frame;
    uint32_t clip_samples;
    uint32_t clip_run_max;
    uint64_t oki_order;
    uint64_t oki_native_emitted;
    uint64_t oki_nonzero;
    uint16_t oki_divisor;
    uint8_t oki_status;
    uint8_t oki_last_invalid;
    uint8_t oki_playing_mask;
    uint64_t coverage_steps;
    uint32_t coverage_base_count;
    uint32_t coverage_prefixed_count;
    uint8_t iff1, iff2, interrupt_mode, bank, pin7;
    uint8_t command_latch, fade_latch;
} qm_sound_bus_state;

/* Allocate the bus and its vendored core once, with every callback bound.
 * Returns NULL on allocation failure. */
qm_sound_bus *qm_sound_bus_init(void);
void qm_sound_bus_dispose(qm_sound_bus *bus);
/* Borrow rom and samples, choose the OKI backend and the explicit sample image
 * length, and clear RAM, latches, counters and the core. `rom` must be the full
 * 0x18000 image: 32 KiB fixed plus two 16 KiB banks, because the bank window
 * decodes up to 0x17FFF. `devices` is the authored qm_sound witness for
 * QM_SOUND_OKI_BACKEND_AUTHORED only. */
void qm_sound_bus_reset(qm_sound_bus *bus, const uint8_t *rom, const uint8_t *samples,
                        size_t samples_length, qm_sound *devices,
                        qm_sound_oki_backend backend);
/* Set the instance-owned output gain in Q15. Unity is the default after init and
 * after every reset; a non-positive gain is refused by leaving unity. The gain
 * applies only to the four-voice mix, never to the authored backend. */
void qm_sound_bus_set_output_gain_q15(qm_sound_bus *bus, int32_t gain_q15);
/* Drive the external held level INT line. The Z80 sees this OR the internal
 * YM timer level, re-asserted before every step while either is high. */
void qm_sound_bus_set_irq(qm_sound_bus *bus, bool level);
/* Step the core up to the absolute main-cycle clock. */
void qm_sound_bus_advance(qm_sound_bus *bus, uint64_t main_cycle);
/* Route one accepted main-bus latch write by byte lane and address range. */
void qm_sound_bus_latch_write(qm_sound_bus *bus, uint32_t address, unsigned size,
                              uint16_t value);
uint8_t qm_sound_bus_read_ram(const qm_sound_bus *bus, uint16_t address);
/* Opcode coverage: prefix 0 is unprefixed; the other values are 0xCB, 0xED,
 * 0xDD and 0xFD. Anything else is not a recorded map. */
bool qm_sound_bus_opcode_seen(const qm_sound_bus *bus, uint8_t prefix, uint8_t opcode);
uint32_t qm_sound_bus_coverage_count(const qm_sound_bus *bus, uint8_t prefix);
/* FNV-1a 64 fold over explicit fields in a fixed order. Never the raw core
 * struct: no pointer, padding byte or host-layout bitfield is folded. The
 * authored backend folds exactly the HEAD fields; the four-voice backend
 * appends the declared OKI block after them. */
uint64_t qm_sound_bus_digest(const qm_sound_bus *bus);
qm_sound_bus_state qm_sound_bus_snapshot(const qm_sound_bus *bus);
/* Total 48 kHz output samples generated since reset, and one by absolute
 * index. Only the retained window is readable: the newest QM_SOUND_PCM_RING
 * samples. A future index (>= emitted) and an evicted index (more than
 * QM_SOUND_PCM_RING samples behind emitted) both return 0. The machine frame
 * slices the ring at the frame boundary inside that window. */
uint64_t qm_sound_bus_pcm_emitted(const qm_sound_bus *bus);
int16_t qm_sound_bus_pcm_at(const qm_sound_bus *bus, uint64_t absolute_index);
/* Bounded OKI command-event ring. Every 0xF002 write on either backend records
 * its 1-based frame and command byte; the count is monotonic and the ring holds
 * the most recent QM_SOUND_OKI_EVENT_RING events. An index beyond the count or
 * evicted from the ring is refused. */
enum { QM_SOUND_OKI_EVENT_RING = 64 };
uint64_t qm_sound_bus_oki_event_count(const qm_sound_bus *bus);
bool qm_sound_bus_oki_event(const qm_sound_bus *bus, uint64_t index,
                            uint32_t *frame, uint8_t *value);

#endif
