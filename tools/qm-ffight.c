/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "qm_ffight.h"
#include "qm_video.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

static const char *member_label(const char *path)
{
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *backslash = strrchr(slash ? slash : path, '\\');
    if (backslash)
        slash = backslash;
#endif
    return slash ? slash + 1 : path;
}

static bool collect_paths(const char *paths[QM_FFIGHT_COUNT], int argc, char **argv)
{
    if (argc - 1 > QM_FFIGHT_COUNT) {
        fputs("Unexpected number of runtime members.\n", stderr);
        return false;
    }
    for (int arg = 1; arg < argc; ++arg) {
        const char *label = member_label(argv[arg]);
        size_t member = 0;
        while (member < QM_FFIGHT_COUNT && strcmp(label, qm_ffight_specs[member].name) != 0)
            ++member;
        if (member == QM_FFIGHT_COUNT) {
            fputs("Unexpected runtime member.\n", stderr);
            return false;
        }
        if (paths[member]) {
            fprintf(stderr, "Duplicate member %s.\n", qm_ffight_specs[member].name);
            return false;
        }
        paths[member] = argv[arg];
    }
    for (size_t member = 0; member < QM_FFIGHT_COUNT; ++member) {
        if (!paths[member]) {
            fprintf(stderr, "Missing member %s.\n", qm_ffight_specs[member].name);
            return false;
        }
    }
    return true;
}

static ssize_t read_retry(int fd, void *buffer, size_t size)
{
    ssize_t count;
    do {
#ifdef _WIN32
        /* The size is at most one member, which fits the narrower count. */
        count = read(fd, buffer, (unsigned)size);
#else
        count = read(fd, buffer, size);
#endif
    } while (count < 0 && errno == EINTR);
    return count;
}

/* Open for binary reading without following a link at the last component. */
static int open_member(const char *path)
{
#ifdef _WIN32
    HANDLE handle = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return -1;
    BY_HANDLE_FILE_INFORMATION info;
    int fd = -1;
    if (GetFileInformationByHandle(handle, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        fd = _open_osfhandle((intptr_t)handle, O_RDONLY | O_BINARY);
    if (fd < 0)
        CloseHandle(handle);
    return fd;
#else
    return open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
#endif
}

/* Give a finished file its final name, failing if that name is taken. */
static bool publish_file(const char *temp, const char *output)
{
#ifdef _WIN32
    return MoveFileA(temp, output) != 0;
#else
    return link(temp, output) == 0;
#endif
}

static bool read_member(const char *path, const qm_ffight_spec *spec, uint8_t *data)
{
    int fd = open_member(path);
    struct stat st;
    bool ok = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
              st.st_size == (off_t)spec->size;
    if (ok) {
        size_t offset = 0;
        while (offset < spec->size) {
            ssize_t count = read_retry(fd, data + offset, spec->size - offset);
            if (count <= 0)
                break;
            offset += (size_t)count;
        }
        uint8_t extra;
        ok = offset == spec->size && read_retry(fd, &extra, 1) == 0;
    }
    if (fd >= 0)
        close(fd);
    if (!ok)
        fprintf(stderr, "Unreadable, non-regular, or wrong-sized member %s.\n", spec->name);
    return ok;
}

static bool layout_matches(const qm_cartridge *cart, const qm_ffight_member *m)
{
    const uint8_t *even = m[0].data;
    const uint8_t *odd = m[1].data;
    const uint8_t vectors[] = {even[0], odd[0], even[1], odd[1],
                               even[2], odd[2], even[3], odd[3]};
    if (cart->program_size != 0x100000 ||
        memcmp(cart->program, vectors, sizeof(vectors)) != 0 ||
        cart->program[0x40000] != m[2].data[0] ||
        cart->program[0x40001] != m[3].data[0] ||
        cart->program[0xffffe] != m[4].data[0x7ffff] ||
        cart->program[0xfffff] != m[4].data[0x7fffe])
        return false;
    for (size_t lane = 0; lane < 4; ++lane) {
        if (memcmp(cart->graphics + 0x1ffff8 + 2 * lane,
                   m[5 + lane].data + 0x7fffe, 2) != 0)
            return false;
    }
    return cart->z80[0x7fff] == m[9].data[0x7fff] &&
           cart->z80[0x8000] == 0 && cart->z80[0xffff] == 0 &&
           cart->z80[0x10000] == m[9].data[0x8000] &&
           cart->z80[0x17fff] == m[9].data[0xffff] &&
           cart->samples[0x1ffff] == m[10].data[0x1ffff] &&
           cart->samples[0x20000] == m[11].data[0] &&
           cart->samples[0x3ffff] == m[11].data[0x1ffff];
}

typedef enum {
    ADMISSION,
    STARTUP,
    CHECKPOINT,
    OBJECT_CLEAR,
    PALETTE_CLEAR,
    PALETTE_POPULATE,
    CPS_B_SELF_TEST,
    PALETTE_SELF_TEST
} witness_mode;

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

enum { STARTUP_CYCLE_LIMIT = 10000000 };

static bool run_startup(qm_machine *machine)
{
    const uint64_t deadline = STARTUP_CYCLE_LIMIT;
    qm_run_result run = qm_machine_run_until(machine, deadline);
    if (run.state == QM_RUN_FAULT) {
        report_stop(run.fault);
        return false;
    }
    if (run.cycles != deadline) {
        fputs("Startup witness failed to reach its cycle budget.\n", stderr);
        return false;
    }
    printf("Startup witness reached its cycle budget: cycles=%" PRIu64
           " state=%s.\n", run.cycles, run.state == QM_RUN_WAITING ? "waiting" : "running");
    return true;
}

static uint16_t register_value(const qm_video *video, uint32_t address)
{
    return address < 0x800140u ? video->cps_a[(address - 0x800100u) / 2u]
                               : video->cps_b[(address - 0x800140u) / 2u];
}

/* The first vblank starts after 240 scanlines of 640 main CPU cycles. */
enum {
    STARTUP_FIRST_VBLANK = 153600,
    PALETTE_OFFSET = 0x14000,
    PALETTE_WORDS = 3072,
    PALETTE_PATTERN_WORDS = 16
};

static bool run_checkpoint(qm_machine *machine, uint64_t *cycles)
{
    static const struct {
        uint32_t address;
        uint16_t value;
    } reference[] = {
        {0x800122, 0x000e}, {0x80016e, 0x12ce}, {0x800100, 0x9000}, {0x800102, 0x9080},
        {0x800104, 0x90c0}, {0x800106, 0x9100}, {0x80010c, 0xffc0}, {0x80010e, 0x0000}
    };
    const size_t required = sizeof(reference) / sizeof(reference[0]);
    const qm_video *video = qm_machine_video(machine);
    size_t matched = 0;
    for (uint64_t deadline = 1; deadline <= STARTUP_FIRST_VBLANK; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return false;
        }
        if (video->register_writes == matched)
            continue;
        uint32_t address = video->last_register_address;
        uint16_t value = register_value(video, address);
        if (video->register_writes != matched + 1 ||
            address != reference[matched].address || value != reference[matched].value) {
            fprintf(stderr, "CPS write %zu differs at cycle=%" PRIu64
                    " address=%06" PRIx32 " value=%04x.\n",
                    matched + 1, run.cycles, address, (unsigned)value);
            return false;
        }
        if (++matched == required) {
            *cycles = run.cycles;
            printf("Matched the ffight startup CPS register checkpoint: cycles=%" PRIu64
                   " writes=%zu.\n", run.cycles, matched);
            return true;
        }
    }
    fputs("CPS register checkpoint was not reached before the first vblank.\n", stderr);
    return false;
}

static bool run_object_clear(qm_machine *machine, uint64_t *cycles)
{
    static const uint16_t expected_counter = 0xffff;
    const qm_video *video = qm_machine_video(machine);
    uint64_t observed = video->ram_writes;
    size_t cleared = 0;
    for (uint64_t deadline = *cycles + 1; deadline <= STARTUP_FIRST_VBLANK; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return false;
        }
        if (video->ram_writes != observed) {
            /* Each completed MOVE.L presents two consecutive word writes. */
            qm_video_ram_write last = qm_video_ram_write_at(video, video->ram_writes - 1);
            if (cleared >= QM_OBJECT_BYTES || video->ram_writes != observed + 2 ||
                last.offset != cleared + 2 ||
                memcmp(video->ram + cleared, (const uint8_t[4]){0}, 4) != 0) {
                fprintf(stderr, "Object RAM write differs at cycle=%" PRIu64
                        " offset=%zx.\n", run.cycles, last.offset);
                return false;
            }
            observed = video->ram_writes;
            cleared += 4;
        }
        if (cleared == QM_OBJECT_BYTES) {
            qm_cpu_state cpu = qm_machine_cpu_state(machine);
            if (cpu.pc != 0x05e818)
                continue;
            if (cpu.address[0] != 0x00900800 || (uint16_t)cpu.data[4] != expected_counter) {
                fprintf(stderr, "Object clear return state differs at cycle=%" PRIu64
                        " A0=%08" PRIx32 " D4=%08" PRIx32 ".\n",
                        run.cycles, cpu.address[0], cpu.data[4]);
                return false;
            }
            *cycles = run.cycles;
            printf("Matched the ffight object RAM clear: cycles=%" PRIu64
                   " words=%zu.\n", run.cycles, cleared / 2);
            return true;
        }
    }
    fputs("Object RAM clear was not reached before the first vblank.\n", stderr);
    return false;
}

static bool run_palette_clear(qm_machine *machine, uint64_t *cycles)
{
    static const uint8_t cleared[PALETTE_WORDS * 2] = {0};
    const qm_video *video = qm_machine_video(machine);
    uint64_t observed = video->ram_writes;
    size_t matched = 0;
    for (uint64_t deadline = *cycles + 1; deadline < STARTUP_FIRST_VBLANK; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return false;
        }
        if (video->ram_writes != observed) {
            size_t offset = PALETTE_OFFSET + 2 * matched;
            qm_video_ram_write last = qm_video_ram_write_at(video, video->ram_writes - 1);
            if (matched == PALETTE_WORDS || video->ram_writes != observed + 1 ||
                last.offset != offset || last.size != 2 ||
                video->ram[offset] != 0 || video->ram[offset + 1] != 0) {
                fprintf(stderr, "Palette RAM write %zu differs at cycle=%" PRIu64
                        " offset=%zx.\n", matched + 1, run.cycles, last.offset);
                return false;
            }
            observed = video->ram_writes;
            ++matched;
        }
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        if (cpu.pc != 0x05e820)
            continue;
        if (matched != PALETTE_WORDS || cpu.address[0] != 0x00915800 ||
            memcmp(video->ram + PALETTE_OFFSET, cleared, sizeof(cleared)) != 0) {
            fprintf(stderr, "Palette clear return state differs at cycle=%" PRIu64
                    " A0=%08" PRIx32 " words=%zu.\n", run.cycles, cpu.address[0], matched);
            return false;
        }
        *cycles = run.cycles;
        printf("Matched the ffight palette RAM clear: cycles=%" PRIu64
               " words=%zu.\n", run.cycles, matched);
        return true;
    }
    fputs("Palette RAM clear was not reached before the first vblank.\n", stderr);
    return false;
}

static bool run_palette_population(qm_machine *machine, uint64_t *cycles,
                                   const uint16_t pattern[PALETTE_PATTERN_WORDS])
{
    const qm_video *video = qm_machine_video(machine);
    uint64_t observed = video->ram_writes;
    uint64_t register_writes = video->register_writes;
    size_t matched = 0;
    for (uint64_t deadline = *cycles + 1; deadline < STARTUP_FIRST_VBLANK; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return false;
        }
        if (video->register_writes != register_writes ||
            video->ram_writes - observed > QM_RECENT_GFX_WRITES) {
            fputs("Unexpected graphics writes before the palette population boundary.\n", stderr);
            return false;
        }
        for (; observed != video->ram_writes; ++observed, ++matched) {
            qm_video_ram_write write = qm_video_ram_write_at(video, observed);
            if (matched == PALETTE_WORDS || write.offset != PALETTE_OFFSET + 2 * matched ||
                write.size != 2 || write.value != pattern[matched % PALETTE_PATTERN_WORDS]) {
                fprintf(stderr, "Palette population write %zu differs at cycle=%" PRIu64
                        " offset=%zx.\n", matched + 1, run.cycles, write.offset);
                return false;
            }
        }
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        if (cpu.pc != 0x05eb7c)
            continue;
        if (matched != PALETTE_WORDS || cpu.address[1] != 0x00915800 ||
            (uint16_t)cpu.data[7] != UINT16_MAX) {
            fprintf(stderr, "Palette population boundary differs at cycle=%" PRIu64
                    " words=%zu.\n", run.cycles, matched);
            return false;
        }
        for (size_t index = 0; index < PALETTE_WORDS; ++index) {
            const uint8_t *bytes = video->ram + PALETTE_OFFSET + 2 * index;
            uint16_t expected = pattern[index % PALETTE_PATTERN_WORDS];
            if (bytes[0] != (uint8_t)(expected >> 8) || bytes[1] != (uint8_t)expected) {
                fprintf(stderr, "Palette population readback differs at word %zu.\n", index + 1);
                return false;
            }
        }
        printf("Matched the ffight palette population: cycles=%" PRIu64
               " words=%zu pc=%06" PRIx32 ".\n", run.cycles, matched, cpu.pc);
        *cycles = run.cycles;
        return true;
    }
    fputs("Palette population was not reached before the first vblank.\n", stderr);
    return false;
}

static bool run_cps_b_self_test(qm_machine *machine, uint64_t *cycles)
{
    static const struct {
        uint32_t pc;
        uint32_t d0;
        uint16_t sr;
    } reference[] = {
        {0x05e846, 0xf8810004, 0x2700}, /* Completed the word read. */
        {0x05e84e, 0xf8810004, 0x2704}, /* Compared the masked result. */
        {0x05e852, 0xf8810004, 0x2704}  /* Took the equality branch. */
    };
    const uint32_t read_pc = 0x05e840;
    const qm_video *video = qm_machine_video(machine);
    uint64_t register_writes = 0, ram_writes = 0;
    bool at_read = false;
    size_t matched = 0;
    for (uint64_t deadline = *cycles + 1; deadline <= STARTUP_CYCLE_LIMIT; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            return false;
        }
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        if (!at_read && cpu.pc == read_pc) {
            at_read = true;
            register_writes = video->register_writes;
            ram_writes = video->ram_writes;
        }
        if (cpu.pc == 0x05e850) {
            fputs("CPS-B self-test branch fell through.\n", stderr);
            return false;
        }
        if (cpu.pc != reference[matched].pc)
            continue;
        qm_cps_b_read read = qm_machine_cps_b_read(machine);
        if (!at_read || !qm_ffight_cps_b_read_matches(read, read_pc) ||
            cpu.data[0] != reference[matched].d0 || cpu.sr != reference[matched].sr ||
            video->register_writes != register_writes || video->ram_writes != ram_writes) {
            fprintf(stderr, "CPS-B self-test differs at cycle=%" PRIu64
                    " pc=%06" PRIx32 " reads=%" PRIu64 " address=%06" PRIx32
                    " value=%04x D0=%08" PRIx32 " SR=%04x.\n",
                    run.cycles, cpu.pc, read.count, read.address, (unsigned)read.value,
                    cpu.data[0], (unsigned)cpu.sr);
            return false;
        }
        if (++matched == sizeof(reference) / sizeof(reference[0])) {
            *cycles = run.cycles;
            printf("Matched the ffight CPS-B self-test: cycles=%" PRIu64
                   " address=%06" PRIx32 " word=%04x pc=%06" PRIx32
                   " D0=%08" PRIx32 " SR=%04x.\n",
                   run.cycles, read.address, (unsigned)read.value, cpu.pc,
                   cpu.data[0], (unsigned)cpu.sr);
            return true;
        }
    }
    fputs("CPS-B self-test was not reached within the startup cycle budget.\n", stderr);
    return false;
}

static bool run_palette_self_test(qm_machine *machine, uint64_t cycles,
                                  const uint16_t pattern[PALETTE_PATTERN_WORDS])
{
    static const uint16_t trials[] = {0, 0x5555, 0xaaaa, 0xffff};
    const qm_palette_test_spec spec = {
        .base = 0x914000, .words = PALETTE_WORDS,
        .original = pattern, .original_count = PALETTE_PATTERN_WORDS,
        .trials = trials, .trial_count = sizeof(trials) / sizeof(trials[0]),
        .access_pc = {0x05ea70, 0x05ea72, 0x05ea74, 0x05ea7a}
    };
    qm_palette_test test = {.spec = &spec};
    bool entered = false;
    bool matched = false;
    uint32_t previous_pc = qm_machine_cpu_state(machine).pc;
    for (uint64_t deadline = cycles + 1; deadline <= STARTUP_CYCLE_LIMIT; ++deadline) {
        qm_run_result run = qm_machine_run_until(machine, deadline);
        if (run.state == QM_RUN_FAULT) {
            report_stop(run.fault);
            break;
        }
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        if (cpu.pc == 0x05ea62 && !entered) {
            if (cpu.address[0] != spec.base || cpu.address[1] != 0x9157fe ||
                cpu.address[6] != 0x05e878) {
                fputs("Palette RAM self-test entry differs.\n", stderr);
                break;
            }
            entered = true;
            qm_machine_observe_graphics(machine, qm_ffight_palette_access, &test);
        }
        if (entered && cpu.pc == 0x05ea76)
            qm_ffight_palette_compare(&test, cpu);
        if (test.mismatch || cpu.pc == 0x05ea8a) {
            fprintf(stderr, "Palette RAM self-test differs at cycle=%" PRIu64
                    " pc=%06" PRIx32 " accesses=%zu comparisons=%zu.\n",
                    run.cycles, cpu.pc, test.accesses, test.comparisons);
            break;
        }
        if (cpu.pc == 0x05e878) {
            matched = entered && previous_pc == 0x05ea88 &&
                      cpu.address[0] == 0x00915800 && cpu.data[1] == 0x0000ffff &&
                      cpu.data[3] == 8 && cpu.sr == 0x2700 &&
                      qm_ffight_palette_complete(&test, machine);
            if (matched) {
                printf("Matched the ffight palette RAM self-test: cycles=%" PRIu64
                       " accesses=%zu comparisons=%zu pc=%06" PRIx32 ".\n",
                       run.cycles, test.accesses, test.comparisons, cpu.pc);
            } else {
                fputs("Palette RAM self-test return or backing RAM differs.\n", stderr);
            }
            break;
        }
        if (run.state == QM_RUN_WAITING || deadline == STARTUP_CYCLE_LIMIT) {
            fputs("Palette RAM self-test return was not reached within the startup cycle budget.\n",
                  stderr);
            break;
        }
        previous_pc = cpu.pc;
    }
    qm_machine_observe_graphics(machine, NULL, NULL);
    return matched;
}

static bool parse_palette_pattern(const char *text, uint16_t pattern[PALETTE_PATTERN_WORDS])
{
    if (strlen(text) != 4u * PALETTE_PATTERN_WORDS ||
        strspn(text, "0123456789abcdefABCDEF") != 4u * PALETTE_PATTERN_WORDS)
        return false;
    for (size_t index = 0; index < PALETTE_PATTERN_WORDS; ++index) {
        char word[5] = {0};
        memcpy(word, text + 4 * index, 4);
        pattern[index] = (uint16_t)strtoul(word, NULL, 16);
    }
    return true;
}

static bool load_and_check(const qm_ffight_member *members, witness_mode mode,
                           const uint16_t pattern[PALETTE_PATTERN_WORDS])
{
    qm_machine *machine = qm_machine_create();
    if (!machine) {
        fputs("Could not allocate the machine.\n", stderr);
        return false;
    }
    qm_ffight_result result = qm_machine_load_ffight(machine, members, QM_FFIGHT_COUNT);
    bool ok = result == QM_FFIGHT_OK;
    if (!ok) {
        if (result == QM_FFIGHT_DIGEST)
            fputs("Runtime member digest mismatch.\n", stderr);
        else
            fputs("Could not admit the exact set.\n", stderr);
    } else if (!layout_matches(qm_machine_cartridge(machine), members)) {
        fputs("Loaded regions failed the independent mapping checks.\n", stderr);
        ok = false;
    } else {
        puts("Verified ffight runtime members and loaded region mapping.");
        if (mode != ADMISSION) {
            ok = qm_machine_reset(machine);
            if (!ok)
                report_stop(qm_machine_run_until(machine, 0).fault);
            else if (mode == STARTUP)
                ok = run_startup(machine);
            else {
                uint64_t cycles;
                ok = run_checkpoint(machine, &cycles);
                if (ok && mode >= OBJECT_CLEAR)
                    ok = run_object_clear(machine, &cycles);
                if (ok && mode >= PALETTE_CLEAR)
                    ok = run_palette_clear(machine, &cycles);
                if (ok && mode >= PALETTE_POPULATE)
                    ok = run_palette_population(machine, &cycles, pattern);
                if (ok && mode >= CPS_B_SELF_TEST)
                    ok = run_cps_b_self_test(machine, &cycles);
                if (ok && mode == PALETTE_SELF_TEST)
                    ok = run_palette_self_test(machine, cycles, pattern);
            }
        }
    }
    qm_machine_destroy(machine);
    return ok;
}

static bool write_bundle(const char *output, const qm_ffight_member *members)
{
    const uint8_t *ordered[QM_FFIGHT_COUNT];
    if (qm_ffight_validate(qm_ffight_specs, members, QM_FFIGHT_COUNT, ordered) != QM_FFIGHT_OK) {
        fputs("Could not verify the exact set for preparation.\n", stderr);
        return false;
    }

    const char suffix[] = ".tmp.XXXXXXXX";
    size_t length = strlen(output);
    char *temp = length <= SIZE_MAX - sizeof(suffix) ? malloc(length + sizeof(suffix)) : NULL;
    if (!temp) {
        fputs("Could not allocate the preparation path.\n", stderr);
        return false;
    }
    memcpy(temp, output, length);
    memcpy(temp + length, suffix, sizeof(suffix));
    int fd = mkstemp(temp);
#ifdef _WIN32
    if (fd >= 0)
        (void)_setmode(fd, O_BINARY);
#endif
    FILE *stream = fd >= 0 ? fdopen(fd, "wb") : NULL;
    bool ok = stream != NULL;
    if (stream) {
        ok = fwrite(qm_ffight_bundle_header, 1, QM_FFIGHT_BUNDLE_HEADER_SIZE, stream)
             == QM_FFIGHT_BUNDLE_HEADER_SIZE;
        for (size_t i = 0; ok && i < QM_FFIGHT_COUNT; ++i)
            ok = fwrite(ordered[i], 1, qm_ffight_specs[i].size, stream) == qm_ffight_specs[i].size;
        if (fclose(stream) != 0)
            ok = false;
    } else if (fd >= 0) {
        close(fd);
    }

    if (ok)
        ok = publish_file(temp, output);
    if (fd >= 0)
        unlink(temp);
    free(temp);
    if (!ok)
        fputs("Could not create the prepared file. Use a new destination.\n", stderr);
    return ok;
}

int main(int argc, char **argv)
{
    witness_mode mode = ADMISSION;
    const char *output = NULL;
    uint16_t pattern[PALETTE_PATTERN_WORDS] = {0};
    if (argc > 1 && strcmp(argv[1], "--prepare") == 0) {
        if (argc < 3 || !argv[2][0]) {
            fputs("Expected a new output path for the prepared file.\n", stderr);
            return EXIT_FAILURE;
        }
        output = argv[2];
        argc -= 2;
        argv += 2;
    } else if (argc > 1 && strcmp(argv[1], "--startup") == 0)
        mode = STARTUP;
    else if (argc > 1 && strcmp(argv[1], "--checkpoint") == 0)
        mode = CHECKPOINT;
    else if (argc > 1 && strcmp(argv[1], "--object-clear") == 0)
        mode = OBJECT_CLEAR;
    else if (argc > 1 && strcmp(argv[1], "--palette-clear") == 0)
        mode = PALETTE_CLEAR;
    else if (argc > 1 && strcmp(argv[1], "--palette-populate") == 0)
        mode = PALETTE_POPULATE;
    else if (argc > 1 && strcmp(argv[1], "--cps-b-self-test") == 0)
        mode = CPS_B_SELF_TEST;
    else if (argc > 1 && strcmp(argv[1], "--palette-self-test") == 0)
        mode = PALETTE_SELF_TEST;
    if (mode != ADMISSION) {
        --argc;
        ++argv;
    }
    if (mode >= PALETTE_POPULATE) {
        if (argc < 2 || !parse_palette_pattern(argv[1], pattern)) {
            fputs("Expected sixteen palette words as 64 hexadecimal digits.\n", stderr);
            return EXIT_FAILURE;
        }
        --argc;
        ++argv;
    }
    const char *paths[QM_FFIGHT_COUNT] = {0};
    if (!collect_paths(paths, argc, argv))
        return EXIT_FAILURE;

    uint8_t *buffers[QM_FFIGHT_COUNT] = {0};
    qm_ffight_member members[QM_FFIGHT_COUNT];
    bool ok = true;
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        const qm_ffight_spec *spec = &qm_ffight_specs[i];
        buffers[i] = malloc(spec->size);
        if (!buffers[i]) {
            fputs("Could not allocate runtime member storage.\n", stderr);
            ok = false;
            break;
        }
        if (!read_member(paths[i], spec, buffers[i])) {
            ok = false;
            break;
        }
        members[i] = (qm_ffight_member){spec->name, buffers[i], spec->size};
    }
    if (ok)
        ok = output ? write_bundle(output, members) : load_and_check(members, mode, pattern);
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        free(buffers[i]);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
