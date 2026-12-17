/* SPDX-License-Identifier: Apache-2.0 */
/* Per-frame state checkpoints for comparison with tools/mame-reference.lua,
 * and an instruction trace of one frame. Uses only the existing internal API. */
#include "qm_ffight.h"
#include "qm_video.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    CYCLES_PER_FRAME = 167680,
    FRAME_LIMIT = 1789,
    NEIGHBOURS = 2,
    LAYER_CONTROL = (0x80016e - 0x800140) / 2,
    VIDEO_CONTROL = (0x800122 - 0x800100) / 2,
    WORK_RAM_BYTES = 0x10000,
    REFUSED = 2
};

enum { PIXELS, GFX, CPSA, CPSB, WORK, FIELDS };
static const char *const field_name[FIELDS] = {"pixels", "gfx", "cpsa", "cpsb", "work"};

typedef struct {
    uint64_t hash[FIELDS];
    uint16_t layers;
    uint16_t video;
} checkpoint;

/* FNV-1a 64 over consecutive little-endian 64-bit words of bytes in guest
 * order. The same definition is in tools/mame-reference.lua. */
static const uint64_t HASH_BASIS = UINT64_C(0xcbf29ce484222325);

static uint64_t hash_word(uint64_t hash, uint64_t word)
{
    return (hash ^ word) * UINT64_C(0x100000001b3);
}

static uint64_t hash_bytes(const uint8_t *bytes, size_t size)
{
    uint64_t hash = HASH_BASIS;
    for (size_t offset = 0; offset + 8 <= size; offset += 8) {
        uint64_t word = 0;
        for (unsigned i = 0; i < 8; ++i)
            word |= (uint64_t)bytes[offset + i] << (8 * i);
        hash = hash_word(hash, word);
    }
    return hash;
}

static uint64_t hash_registers(const uint16_t registers[32])
{
    uint8_t bytes[64];
    for (size_t i = 0; i < 32; ++i) {
        bytes[2 * i] = (uint8_t)(registers[i] >> 8);
        bytes[2 * i + 1] = (uint8_t)registers[i];
    }
    return hash_bytes(bytes, sizeof(bytes));
}

/* Alpha is masked: each pixel contributes its blue, green and red bytes. */
static uint64_t hash_pixels(const uint32_t *pixels)
{
    uint64_t hash = HASH_BASIS;
    for (size_t i = 0; i < (size_t)QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT; i += 2)
        hash = hash_word(hash, (pixels[i] & UINT32_C(0xffffff)) |
                               ((uint64_t)(pixels[i + 1] & UINT32_C(0xffffff)) << 32));
    return hash;
}

static bool snapshot(const qm_machine *machine, qm_video *scratch, checkpoint *out)
{
    static uint8_t work[WORK_RAM_BYTES];
    for (uint32_t offset = 0; offset < WORK_RAM_BYTES; offset += 2) {
        uint16_t word;
        if (!qm_machine_read_word(machine, UINT32_C(0xff0000) + offset, &word))
            return false;
        work[offset] = (uint8_t)(word >> 8);
        work[offset + 1] = (uint8_t)word;
    }
    /* Render a copy so observation never changes the machine. */
    *scratch = *qm_machine_video(machine);
    qm_video_render(scratch, qm_machine_cartridge(machine)->graphics,
                    QM_FFIGHT_GRAPHICS_BYTES);
    out->hash[PIXELS] = hash_pixels(scratch->pixels);
    out->hash[GFX] = hash_bytes(scratch->ram, sizeof(scratch->ram));
    out->hash[CPSA] = hash_registers(scratch->cps_a);
    out->hash[CPSB] = hash_registers(scratch->cps_b);
    out->hash[WORK] = hash_bytes(work, sizeof(work));
    out->layers = scratch->cps_b[LAYER_CONTROL];
    out->video = scratch->cps_a[VIDEO_CONTROL];
    return true;
}

/* The reference samples frame N at N frame periods after reset. The machine's
 * own vblank is earlier in each period; see the phase witness record. */
static uint64_t frame_cycle(unsigned frame)
{
    return (uint64_t)frame * CYCLES_PER_FRAME;
}

static void report_stop(qm_fault fault)
{
    static const char *const faults[] = {
        [QM_FAULT_ALIGNMENT] = "alignment",
        [QM_FAULT_BUS] = "bus",
        [QM_FAULT_VECTOR] = "vector",
        [QM_FAULT_FRAME] = "frame",
        [QM_FAULT_OPCODE] = "opcode",
        [QM_FAULT_CPU_STATE] = "cpu-state",
        [QM_FAULT_SOUND] = "sound"
    };
    fprintf(stderr, "Guest stop: kind=%s cycle=%" PRIu64 " pc=%06" PRIx32
            " address=%06" PRIx32 " opcode=%04x.\n",
            faults[fault.kind], fault.cycle, fault.pc, fault.address, (unsigned)fault.opcode);
}

static void print_checkpoint(unsigned frame, const checkpoint *c)
{
    printf("F %u pixels=%016" PRIx64 " layers=%04x video=%04x gfx=%016" PRIx64
           " cpsa=%016" PRIx64 " cpsb=%016" PRIx64 " work=%016" PRIx64 "\n",
           frame, c->hash[PIXELS], (unsigned)c->layers, (unsigned)c->video,
           c->hash[GFX], c->hash[CPSA], c->hash[CPSB], c->hash[WORK]);
}

/* Fill frames[1..count]. Stops at the frame limit or the first guest stop. */
static bool run_frames(qm_machine *machine, checkpoint *frames, unsigned *count)
{
    qm_video *scratch = malloc(sizeof(*scratch));
    if (!scratch)
        return false;
    bool ok = true;
    *count = 0;
    for (unsigned frame = 1; ok && frame <= FRAME_LIMIT; ++frame) {
        qm_run_result run = qm_machine_run_until(machine, frame_cycle(frame));
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            break;
        }
        ok = run.cycles == frame_cycle(frame) && snapshot(machine, scratch, &frames[frame]);
        if (ok)
            *count = frame;
    }
    free(scratch);
    return ok;
}

/* Read the reference lines for consecutive frames starting at 1. */
static bool read_reference(const char *path, checkpoint *frames, unsigned *count)
{
    FILE *stream = fopen(path, "r");
    if (!stream)
        return false;
    char line[256];
    bool ok = true;
    *count = 0;
    while (ok && fgets(line, sizeof(line), stream)) {
        unsigned frame = 0, layers = 0, video = 0;
        checkpoint c = {0};
        ok = *count < FRAME_LIMIT &&
             sscanf(line, "F %u pixels=%" SCNx64 " layers=%x video=%x gfx=%" SCNx64
                    " cpsa=%" SCNx64 " cpsb=%" SCNx64 " work=%" SCNx64,
                    &frame, &c.hash[PIXELS], &layers, &video, &c.hash[GFX],
                    &c.hash[CPSA], &c.hash[CPSB], &c.hash[WORK]) == 8 &&
             frame == *count + 1;
        if (ok)
            frames[++*count] = c;
    }
    if (ferror(stream))
        ok = false;
    if (fclose(stream) != 0)
        ok = false;
    return ok && *count > 0;
}

static void compare(const checkpoint *own, unsigned own_count,
                    const checkpoint *reference, unsigned reference_count)
{
    unsigned shared = own_count < reference_count ? own_count : reference_count;
    printf("compared frames: %u\n", shared);
    for (unsigned field = 0; field < FIELDS; ++field) {
        unsigned frame = 1;
        while (frame <= shared && own[frame].hash[field] == reference[frame].hash[field])
            ++frame;
        if (frame > shared) {
            printf("first differing frame %s: none\n", field_name[field]);
            continue;
        }
        unsigned near = frame > NEIGHBOURS ? frame - NEIGHBOURS : 1;
        while (near <= frame + NEIGHBOURS && near <= reference_count &&
               own[frame].hash[field] != reference[near].hash[field])
            ++near;
        if (near <= frame + NEIGHBOURS && near <= reference_count)
            printf("first differing frame %s: %u (equals reference frame %u, within 2)\n",
                   field_name[field], frame, near);
        else
            printf("first differing frame %s: %u (no equal reference frame within 2)\n",
                   field_name[field], frame);
    }
}

/* One PC per instruction completed or in progress during the frame. Instruction
 * boundaries are seen as a change of PC, registers or SR, so a branch to itself
 * that changes nothing is listed once. */
static void trace_frame(qm_machine *machine, unsigned frame)
{
    qm_run_result run = {0};
    if (frame > 1)
        run = qm_machine_run_until(machine, frame_cycle(frame - 1));
    if (run.state == QM_RUN_FAULT) {
        report_stop(run.fault);
        return;
    }
    uint64_t cycle = frame > 1 ? frame_cycle(frame - 1) : 0;
    qm_cpu_state previous = qm_machine_cpu_state(machine);
    printf("%06" PRIx32 "\n", previous.pc);
    while (cycle < frame_cycle(frame)) {
        run = qm_machine_run_until(machine, ++cycle);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return;
        }
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        if (cpu.pc == previous.pc && cpu.sr == previous.sr &&
            memcmp(cpu.data, previous.data, sizeof(cpu.data)) == 0 &&
            memcmp(cpu.address, previous.address, sizeof(cpu.address)) == 0)
            continue;
        previous = cpu;
        if (cycle < frame_cycle(frame))
            printf("%06" PRIx32 "\n", cpu.pc);
    }
}

static qm_machine *load_bundle(const char *path)
{
    size_t size = qm_ffight_bundle_size();
    uint8_t *bytes = malloc(size + 1);
    FILE *stream = bytes ? fopen(path, "rb") : NULL;
    bool ok = stream && fread(bytes, 1, size + 1, stream) == size && !ferror(stream);
    if (stream && fclose(stream) != 0)
        ok = false;
    qm_machine *machine = ok ? qm_machine_create() : NULL;
    ok = machine && qm_machine_load_ffight_bundle(machine, bytes, size) == QM_FFIGHT_OK &&
         qm_machine_reset(machine);
    free(bytes);
    if (!ok) {
        qm_machine_destroy(machine);
        return NULL;
    }
    return machine;
}

static int usage(void)
{
    fputs("usage: qm-checkpoint --emit BUNDLE\n"
          "       qm-checkpoint --compare BUNDLE REFFILE\n"
          "       qm-checkpoint --trace-frame BUNDLE FRAME\n", stderr);
    return REFUSED;
}

int main(int argc, char **argv)
{
    bool emit = argc == 3 && strcmp(argv[1], "--emit") == 0;
    bool comparing = argc == 4 && strcmp(argv[1], "--compare") == 0;
    bool tracing = argc == 4 && strcmp(argv[1], "--trace-frame") == 0;
    if (!emit && !comparing && !tracing)
        return usage();
    unsigned long target = 0;
    if (tracing) {
        size_t length = strlen(argv[3]);
        if (length == 0 || length > 4 || strspn(argv[3], "0123456789") != length)
            return usage();
        target = strtoul(argv[3], NULL, 10);
        if (target < 1 || target > FRAME_LIMIT)
            return usage();
    }

    static checkpoint own[FRAME_LIMIT + 1];
    static checkpoint reference[FRAME_LIMIT + 1];
    unsigned own_count = 0, reference_count = 0;
    if (comparing && !read_reference(argv[3], reference, &reference_count)) {
        fputs("Refused: unreadable or malformed reference lines.\n", stderr);
        return REFUSED;
    }
    qm_machine *machine = load_bundle(argv[2]);
    if (!machine) {
        fputs("Refused: the prepared content was not admitted.\n", stderr);
        return REFUSED;
    }
    int status = EXIT_SUCCESS;
    if (tracing) {
        trace_frame(machine, (unsigned)target);
    } else if (!run_frames(machine, own, &own_count)) {
        fputs("Could not take the checkpoints.\n", stderr);
        status = EXIT_FAILURE;
    } else if (emit) {
        for (unsigned frame = 1; frame <= own_count; ++frame)
            print_checkpoint(frame, &own[frame]);
    } else {
        compare(own, own_count, reference, reference_count);
    }
    qm_machine_destroy(machine);
    return status;
}
