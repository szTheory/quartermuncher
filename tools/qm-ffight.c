/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "qm_ffight.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *member_label(const char *path)
{
    const char *slash = strrchr(path, '/');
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
        count = read(fd, buffer, size);
    } while (count < 0 && errno == EINTR);
    return count;
}

static bool read_member(const char *path, const qm_ffight_spec *spec, uint8_t *data)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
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

static bool run_startup(qm_machine *machine)
{
    const uint64_t deadline = 10000000;
    bool reset = qm_machine_reset(machine);
    qm_run_result run = qm_machine_run_until(machine, reset ? deadline : 0);
    if (run.state == QM_RUN_FAULT) {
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
                faults[run.fault.kind], run.fault.cycle, run.fault.pc,
                run.fault.address, (unsigned)run.fault.opcode);
        return false;
    }
    if (!reset || run.cycles != deadline) {
        fputs("Startup witness failed to reach its cycle budget.\n", stderr);
        return false;
    }
    printf("Startup witness reached its cycle budget: cycles=%" PRIu64
           " state=%s.\n", run.cycles, run.state == QM_RUN_WAITING ? "waiting" : "running");
    return true;
}

static bool load_and_check(const qm_ffight_member *members, bool startup)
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
        if (startup)
            ok = run_startup(machine);
    }
    qm_machine_destroy(machine);
    return ok;
}

int main(int argc, char **argv)
{
    bool startup = argc > 1 && strcmp(argv[1], "--startup") == 0;
    if (startup) {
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
        ok = load_and_check(members, startup);
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        free(buffers[i]);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
