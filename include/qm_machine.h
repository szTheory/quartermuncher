/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_MACHINE_H
#define QM_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct qm_machine qm_machine;

typedef enum {
    QM_LOAD_OK,
    QM_LOAD_ARGUMENT,
    QM_LOAD_FORMAT,
    QM_LOAD_VERSION,
    QM_LOAD_PROFILE,
    QM_LOAD_MEMBER,
    QM_LOAD_ORDER,
    QM_LOAD_SIZE,
    QM_LOAD_MEMORY
} qm_load_result;

typedef enum {
    QM_RUN_NO_MEDIA,
    QM_RUN_REQUIRES_RESET,
    QM_RUN_RUNNING,
    QM_RUN_WAITING,
    QM_RUN_FAULT
} qm_run_state;

typedef enum {
    QM_FAULT_NONE,
    QM_FAULT_ALIGNMENT,
    QM_FAULT_BUS,
    QM_FAULT_VECTOR,
    QM_FAULT_FRAME,
    QM_FAULT_OPCODE,
    QM_FAULT_CPU_STATE,
    QM_FAULT_SOUND
} qm_fault_kind;

typedef struct {
    qm_fault_kind kind;
    uint64_t cycle;
    uint32_t pc;
    uint32_t address;
    uint16_t opcode;
} qm_fault;

typedef struct {
    qm_run_state state;
    uint64_t cycles;
    qm_fault fault;
} qm_run_result;

enum {
    QM_VIDEO_WIDTH = 384,
    QM_VIDEO_HEIGHT = 224,
    QM_AUDIO_RATE = 48000
};

enum {
    QM_P1_RIGHT = 1u << 0, QM_P1_LEFT = 1u << 1,
    QM_P1_DOWN = 1u << 2, QM_P1_UP = 1u << 3,
    QM_P1_BUTTON1 = 1u << 4, QM_P1_BUTTON2 = 1u << 5, QM_P1_BUTTON3 = 1u << 6,
    QM_P2_RIGHT = 1u << 8, QM_P2_LEFT = 1u << 9,
    QM_P2_DOWN = 1u << 10, QM_P2_UP = 1u << 11,
    QM_P2_BUTTON1 = 1u << 12, QM_P2_BUTTON2 = 1u << 13, QM_P2_BUTTON3 = 1u << 14,
    QM_P1_COIN = 1u << 16, QM_P1_START = 1u << 17,
    QM_P2_COIN = 1u << 18, QM_P2_START = 1u << 19, QM_SERVICE = 1u << 20
};

/* XRGB8888 pixels and signed mono samples. Views last until the next call
 * that advances, resets, or destroys this machine. */
typedef struct {
    uint64_t cycles;
    const uint32_t *pixels;
    const int16_t *pcm;
    size_t pcm_count;
} qm_frame;

qm_machine *qm_machine_create(void);
void qm_machine_destroy(qm_machine *machine);
qm_load_result qm_machine_load(qm_machine *machine, const void *data, size_t length);
bool qm_machine_reset(qm_machine *machine);
/* Run toward an absolute deadline in elapsed 68000 cycles since reset.
 * A call advances at most 10000000 cycles. The returned cycle count indicates
 * whether the deadline was reached. The state describes the guest, not why
 * this call returned. Deadlines already reached do not advance the guest. */
qm_run_result qm_machine_run_until(qm_machine *machine, uint64_t deadline);
bool qm_machine_read_word(const qm_machine *machine, uint32_t address, uint16_t *word);
/* Advance an authored diagnostic or retail startup cartridge to the next
 * multiple of the frame period (167680 cycles), sampling logical active-high
 * cabinet inputs at the start. Retail pixels are drawn at vblank entry, on that
 * boundary. Retail PCM is the frame's real 48 kHz slice: 804 or 805 samples.
 * Returns false once the guest has faulted. */
bool qm_machine_run_frame(qm_machine *machine, uint32_t buttons, qm_frame *frame);
/* The one stopped-guest silence helper. Advance one frame period on the same
 * absolute index, returning the 804/805 zero samples the frame carries. It
 * never steps the guest, the Z80 or the sound-bus ring, so a later real frame
 * slices from its own boundary without a gap. A stopped run must be followed
 * by a reset before any real frame: a later advance would otherwise replay the
 * skipped interval from the bus's stale main cycle. */
bool qm_machine_silence_frame(qm_machine *machine, qm_frame *frame);

#endif
