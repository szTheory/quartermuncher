/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_FFIGHT_H
#define QM_FFIGHT_H

#include "qm_internal.h"

enum { QM_FFIGHT_COUNT = 12 };

typedef struct {
    const char *name;
    size_t size;
    uint32_t crc32;
    const char *sha1;
} qm_ffight_spec;

typedef struct {
    const char *name;
    const uint8_t *data;
    size_t size;
} qm_ffight_member;

typedef enum {
    QM_FFIGHT_OK,
    QM_FFIGHT_ARGUMENT,
    QM_FFIGHT_MISSING,
    QM_FFIGHT_DUPLICATE,
    QM_FFIGHT_UNEXPECTED,
    QM_FFIGHT_SIZE,
    QM_FFIGHT_DIGEST,
    QM_FFIGHT_MEMORY
} qm_ffight_result;

extern const qm_ffight_spec qm_ffight_specs[QM_FFIGHT_COUNT];

qm_ffight_result qm_ffight_validate(
    const qm_ffight_spec specs[QM_FFIGHT_COUNT],
    const qm_ffight_member *members, size_t count,
    const uint8_t *ordered[QM_FFIGHT_COUNT]);

void qm_ffight_assemble(qm_cartridge *cart,
                        const uint8_t *ordered[QM_FFIGHT_COUNT]);

bool qm_ffight_cps_b_read_matches(qm_cps_b_read read, uint32_t pc);

qm_ffight_result qm_machine_load_ffight(qm_machine *machine,
                                        const qm_ffight_member *members,
                                        size_t count);

#endif
