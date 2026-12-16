/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_FFIGHT_H
#define QM_FFIGHT_H

#include "qm_internal.h"

enum { QM_FFIGHT_COUNT = 12, QM_FFIGHT_BUNDLE_HEADER_SIZE = 8 };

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
extern const uint8_t qm_ffight_bundle_header[QM_FFIGHT_BUNDLE_HEADER_SIZE];

size_t qm_ffight_bundle_size(void);
qm_ffight_result qm_machine_load_ffight_bundle(qm_machine *machine,
                                               const void *data, size_t size);

qm_ffight_result qm_ffight_validate(
    const qm_ffight_spec specs[QM_FFIGHT_COUNT],
    const qm_ffight_member *members, size_t count,
    const uint8_t *ordered[QM_FFIGHT_COUNT]);

void qm_ffight_assemble(qm_cartridge *cart,
                        const uint8_t *ordered[QM_FFIGHT_COUNT]);

bool qm_ffight_cps_b_read_matches(qm_cps_b_read read, uint32_t pc);

typedef struct {
    uint32_t base;
    size_t words;
    const uint16_t *original;
    size_t original_count;
    const uint16_t *trials;
    size_t trial_count;
    uint32_t access_pc[4];
} qm_palette_test_spec;

typedef struct {
    const qm_palette_test_spec *spec;
    size_t accesses;
    size_t comparisons;
    bool mismatch;
} qm_palette_test;

void qm_ffight_palette_access(void *context, qm_graphics_access access);
void qm_ffight_palette_compare(qm_palette_test *test, qm_cpu_state cpu);
bool qm_ffight_palette_complete(const qm_palette_test *test, const qm_machine *machine);

qm_ffight_result qm_machine_load_ffight(qm_machine *machine,
                                        const qm_ffight_member *members,
                                        size_t count);

#endif
