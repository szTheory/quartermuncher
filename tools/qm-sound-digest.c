/* SPDX-License-Identifier: Apache-2.0 */
/* Native authored sound-state and PCM digest: one path-free fixed-order line. */
#include "qm_internal.h"
#include "phase2_fixture.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FRAMES = 12,
    FIRST_INPUT_FRAMES = 5,
    LONG_MAX_FRAMES = 3600,
    REFUSED = 2
};

static const uint64_t HASH_BASIS = UINT64_C(0xcbf29ce484222325);
static const uint64_t HASH_PRIME = UINT64_C(0x100000001b3);

/* The same FNV-1a 64 basis and prime as tools/qm-checkpoint.c, applied to the
 * 16-bit little-endian byte stream of each PCM sample in frame order. */
static uint64_t pcm_word(uint64_t hash, int16_t sample)
{
    uint16_t word = (uint16_t)sample;
    hash = (hash ^ (uint64_t)(word & 0xFFu)) * HASH_PRIME;
    hash = (hash ^ (uint64_t)(word >> 8)) * HASH_PRIME;
    return hash;
}

static int usage(void)
{
    fputs("usage: qm-sound-digest [--corrupt-version | --long FRAMES]\n", stderr);
    return REFUSED;
}

/* The fixed authored scene: START, COIN, COIN, START, RIGHT, then idle
 * frames, so the PCM and sound state are reproducible. The long form runs the
 * same scene for the full 60 emulated seconds and certifies that every frame
 * carries 804 or 805 samples and the keyed window has no silent gap; silence
 * before key-on and after key-off is allowed. */
static int run_scene(unsigned frames, bool certify)
{
    static const uint32_t buttons[FIRST_INPUT_FRAMES] = {
        QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
    };
    bool non_silent[LONG_MAX_FRAMES] = {false};
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    if (!machine || !fixture) {
        free(fixture);
        qm_machine_destroy(machine);
        fputs("Refused: the authored fixture could not be built.\n", stderr);
        return REFUSED;
    }
    qm_load_result loaded = qm_machine_load(machine, fixture, PHASE2_BYTES);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    if (loaded != QM_LOAD_OK || !qm_machine_reset(machine)) {
        qm_machine_destroy(machine);
        fputs("Refused: the authored fixture was not admitted.\n", stderr);
        return REFUSED;
    }

    uint64_t pcm = HASH_BASIS;
    qm_frame frame = {0};
    for (unsigned i = 0; i < frames; ++i) {
        uint32_t input = i < FIRST_INPUT_FRAMES ? buttons[i] : 0;
        if (!qm_machine_run_frame(machine, input, &frame)) {
            qm_machine_destroy(machine);
            fputs("Refused: the authored scene faulted.\n", stderr);
            return REFUSED;
        }
        if (certify && frame.pcm_count != 804 && frame.pcm_count != 805) {
            qm_machine_destroy(machine);
            fputs("Refused: the long authored run produced a frame of the wrong length.\n",
                  stderr);
            return REFUSED;
        }
        for (size_t s = 0; s < frame.pcm_count; ++s) {
            pcm = pcm_word(pcm, frame.pcm[s]);
            if (frame.pcm[s] != 0)
                non_silent[i] = true;
        }
    }

    if (certify) {
        unsigned first = 0;
        while (first < frames && !non_silent[first])
            ++first;
        unsigned last = frames;
        while (last > 0 && !non_silent[last - 1])
            --last;
        if (first == frames) {
            qm_machine_destroy(machine);
            fputs("Refused: the long authored run keyed no voice.\n", stderr);
            return REFUSED;
        }
        for (unsigned i = first; i < last; ++i) {
            if (!non_silent[i]) {
                qm_machine_destroy(machine);
                fputs("Refused: the long authored run had a silent gap.\n", stderr);
                return REFUSED;
            }
        }
    }

    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    if (!sound) {
        qm_machine_destroy(machine);
        fputs("Refused: the sound bus is absent.\n", stderr);
        return REFUSED;
    }
    uint64_t digest = qm_sound_bus_digest(sound);
    printf("frames=%u sound=%016" PRIx64 " pcm=%016" PRIx64
           " mode=%u iff1=%u tdeficit=%" PRIu64
           " holes_r=%u holes_w=%u coverage=%u:%u\n",
           frames, digest, pcm, (unsigned)state.interrupt_mode,
           (unsigned)state.iff1, state.deficit_max, (unsigned)state.holes_read,
           (unsigned)state.holes_write, (unsigned)state.coverage_base_count,
           (unsigned)state.coverage_prefixed_count);
    qm_machine_destroy(machine);
    return EXIT_SUCCESS;
}

/* A version-2 fixture must be refused by the loader, path-free. */
static int run_corrupt_version(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    if (!machine || !fixture) {
        free(fixture);
        qm_machine_destroy(machine);
        fputs("Refused: the authored fixture could not be built.\n", stderr);
        return REFUSED;
    }
    fixture[4] = 2; /* The QMD0 version byte. */
    qm_load_result loaded = qm_machine_load(machine, fixture, PHASE2_BYTES);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    qm_machine_destroy(machine);
    if (loaded != QM_LOAD_VERSION) {
        fputs("Refused: the version-2 fixture was not refused as expected.\n", stderr);
        return REFUSED;
    }
    fputs("Refused: unsupported media version.\n", stderr);
    return REFUSED;
}

int main(int argc, char **argv)
{
    if (argc == 1)
        return run_scene(FRAMES, false);
    if (argc == 2 && strcmp(argv[1], "--corrupt-version") == 0)
        return run_corrupt_version();
    if (argc == 3 && strcmp(argv[1], "--long") == 0) {
        char *end = NULL;
        unsigned long value = strtoul(argv[2], &end, 10);
        if (argv[2][0] == '\0' || end == NULL || *end != '\0' ||
            value < 1 || value > LONG_MAX_FRAMES) {
            fputs("Refused: the long frame count is outside 1..3600.\n", stderr);
            return REFUSED;
        }
        return run_scene((unsigned)value, true);
    }
    return usage();
}
