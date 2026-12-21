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
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

enum {
    EXPLORE_DEFAULT_FRAMES = 600,
    EXPLORE_MAX_FRAMES = 100000,
    EXPLORE_MAX_MEMBERS = 64,
    EXPLORE_MAX_TOTAL_BYTES = 0x1000000
};

/* The authored fixture sizes and digests mirror tests/test_ffight.c. The
 * control proves this runner boots and advances a guest without owner media. */
static const size_t fixture_sizes[QM_FFIGHT_COUNT] = {
    0x20000, 0x20000, 0x20000, 0x20000, 0x80000,
    0x80000, 0x80000, 0x80000, 0x80000, 0x10000, 0x20000, 0x20000
};

static const struct {
    uint32_t crc32;
    const char *sha1;
} fixture_digests[QM_FFIGHT_COUNT] = {
    {UINT32_C(0x0bb37316), "f5c757dd10d1ec32323a35a29a611d72bcb41f53"},
    {UINT32_C(0xa70c68b5), "135fcb471f910c001498af5190909864d7f70945"},
    {UINT32_C(0x64a0ec0d), "b344fd6fea3b6967bb559e3cfaec41d3ad06286a"},
    {UINT32_C(0xae0c5cc4), "d8af47bbab43b572b65d1a80b0812bbc10e7d258"},
    {UINT32_C(0x623fd1f5), "502c13371ae556565ec00075e59ef250fd095f7a"},
    {UINT32_C(0x4988db2a), "a0450f221dc14b8352ceeb7c3ccd3a7d78671356"},
    {UINT32_C(0x87f3b29a), "9abaf2d6abcac087ab72cbd422ba59be5df56e85"},
    {UINT32_C(0x21677353), "f2b57e41bda4d4f646f7395840af775a7b435bf2"},
    {UINT32_C(0xb206f8eb), "40d7a224911c8dd1e36f2b6fb66307f834b1cada"},
    {UINT32_C(0x9586cd46), "4cce8b2f2c80c165cd2516c3647da349cef3de30"},
    {UINT32_C(0xb84d51fc), "00770227e1d405e39f3e4699fccf9d4eeecbf269"},
    {UINT32_C(0x72e1e135), "81af4076f0a5b25421e28033efb4ab38452a9d3b"}
};

static int usage(void)
{
    fputs("usage: qm-explore-set --authored-control [--frames N] | "
          "--name NAME --member NAME=PATH [--member NAME=PATH ...] [--frames N]\n",
          stderr);
    return 2;
}

static bool parse_frames(const char *text, unsigned *frames)
{
    if (!text || text[0] == '\0')
        return false;
    char *end = NULL;
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || !end || *end != '\0' ||
        value < 1 || value > (unsigned long)EXPLORE_MAX_FRAMES)
        return false;
    *frames = (unsigned)value;
    return true;
}

static bool member_name_ok(const char *name)
{
    if (!name || name[0] == '\0')
        return false;
    for (const char *character = name; *character; ++character) {
        char value = *character;
        if (!((value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
              (value >= '0' && value <= '9') || value == '.' || value == '_' ||
              value == '-'))
            return false;
    }
    return strstr(name, "..") == NULL;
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

static bool read_member(const char *name, const char *path, uint8_t **data, size_t *size)
{
    int fd = open_member(path);
    struct stat info;
    bool ok = fd >= 0 && fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
              info.st_size >= 0 &&
              (uintmax_t)info.st_size <= (uintmax_t)EXPLORE_MAX_TOTAL_BYTES;
    if (!ok) {
        if (fd >= 0)
            close(fd);
        fprintf(stderr, "explore refused: unreadable member %s\n", name);
        return false;
    }

    size_t length = (size_t)info.st_size;
    uint8_t *buffer = malloc(length > 0 ? length : 1);
    if (!buffer) {
        close(fd);
        fprintf(stderr, "explore refused: memory for member %s\n", name);
        return false;
    }

    size_t offset = 0;
    while (offset < length) {
        ssize_t count = read_retry(fd, buffer + offset, length - offset);
        if (count <= 0)
            break;
        offset += (size_t)count;
    }
    uint8_t extra = 0;
    ok = offset == length && read_retry(fd, &extra, 1) == 0;
    close(fd);
    if (!ok) {
        free(buffer);
        fprintf(stderr, "explore refused: unreadable member %s\n", name);
        return false;
    }
    *data = buffer;
    *size = length;
    return true;
}

static void make_fixture(uint8_t *data, size_t index, size_t size)
{
    static const uint8_t vector_even[] = {0x00, 0x80, 0x00, 0x00};
    static const uint8_t vector_odd[] = {0xff, 0x00, 0x08, 0x00};
    static const uint8_t swapped_stop[] = {0x72, 0x4e, 0x00, 0x27};
    memset(data, (int)(index + 1), size);
    data[0] = (uint8_t)(0x20 + index);
    data[1] = (uint8_t)(0x40 + index);
    data[2] = (uint8_t)(0x60 + index);
    data[3] = (uint8_t)(0x80 + index);
    data[size - 2] = (uint8_t)(0xa0 + index);
    data[size - 1] = (uint8_t)(0xc0 + index);
    switch (index) {
    case 0:
        memcpy(data, vector_even, sizeof(vector_even));
        break;
    case 1:
        memcpy(data, vector_odd, sizeof(vector_odd));
        break;
    case 4:
        memcpy(data, swapped_stop, sizeof(swapped_stop));
        break;
    case 9:
        data[0x7fff] = 0x48;
        data[0x8000] = 0x84;
        break;
    default:
        break;
    }
}

static const char *result_name(qm_ffight_result result)
{
    switch (result) {
    case QM_FFIGHT_OK: return "ok";
    case QM_FFIGHT_ARGUMENT: return "argument";
    case QM_FFIGHT_MISSING: return "missing";
    case QM_FFIGHT_DUPLICATE: return "duplicate";
    case QM_FFIGHT_UNEXPECTED: return "unexpected";
    case QM_FFIGHT_SIZE: return "size";
    case QM_FFIGHT_DIGEST: return "digest";
    case QM_FFIGHT_MEMORY: return "memory";
    }
    return "argument";
}

static void fault_blocker(qm_fault_kind kind, const char **blocker, const char **detail)
{
    switch (kind) {
    case QM_FAULT_ALIGNMENT:
        *blocker = "cpu-alignment";
        *detail = "alignment";
        break;
    case QM_FAULT_BUS:
        *blocker = "cpu-bus";
        *detail = "bus";
        break;
    case QM_FAULT_VECTOR:
        *blocker = "cpu-vector";
        *detail = "vector";
        break;
    case QM_FAULT_FRAME:
        *blocker = "cpu-frame";
        *detail = "frame";
        break;
    case QM_FAULT_OPCODE:
        *blocker = "cpu-opcode";
        *detail = "opcode";
        break;
    case QM_FAULT_SOUND:
        /* Guest stop kinds share one stable matrix vocabulary. */
        *blocker = "cpu-state";
        *detail = "sound";
        break;
    case QM_FAULT_CPU_STATE:
    case QM_FAULT_NONE:
    default:
        *blocker = "cpu-state";
        *detail = "cpu-state";
        break;
    }
}

static bool screen_nonblank(const qm_frame *frame)
{
    if (!frame->pixels)
        return false;
    size_t count = (size_t)QM_VIDEO_WIDTH * (size_t)QM_VIDEO_HEIGHT;
    for (size_t index = 0; index < count; ++index) {
        if (frame->pixels[index] != 0)
            return true;
    }
    return false;
}

/* Run the bounded frame budget and print the one stable explore line. */
static int run_frames(qm_machine *machine, const char *set_name, size_t members,
                      unsigned frames)
{
    qm_frame frame = {0};
    bool faulted = false;
    for (unsigned index = 0; index < frames; ++index) {
        if (!qm_machine_run_frame(machine, 0, &frame)) {
            faulted = true;
            break;
        }
    }

    qm_run_result run = qm_machine_run_until(machine, 0);
    if (faulted || run.state == QM_RUN_FAULT) {
        const char *blocker = "cpu-state";
        const char *detail = "cpu-state";
        fault_blocker(run.fault.kind, &blocker, &detail);
        printf("explore set=%s members=%zu validated=pass blocker=%s detail=%s\n",
               set_name, members, blocker, detail);
        return 1;
    }

    printf("explore set=%s members=%zu validated=pass blocker=none frames=%u"
           " cycles=%" PRIu64 " state=%s screen=%s\n",
           set_name, members, frames, run.cycles,
           run.state == QM_RUN_WAITING ? "waiting" : "running",
           screen_nonblank(&frame) ? "nonblank" : "blank");
    return 0;
}

static int authored_control(const char *set_name, unsigned frames)
{
    qm_ffight_spec specs[QM_FFIGHT_COUNT];
    qm_ffight_member members[QM_FFIGHT_COUNT];
    uint8_t *buffers[QM_FFIGHT_COUNT] = {0};
    bool ok = true;

    for (size_t index = 0; index < QM_FFIGHT_COUNT; ++index) {
        size_t size = fixture_sizes[index];
        buffers[index] = malloc(size);
        if (!buffers[index]) {
            ok = false;
            break;
        }
        make_fixture(buffers[index], index, size);
        members[index] = (qm_ffight_member){
            qm_ffight_specs[index].name, buffers[index], size
        };
        specs[index] = (qm_ffight_spec){
            qm_ffight_specs[index].name, size,
            fixture_digests[index].crc32, fixture_digests[index].sha1
        };
    }

    const uint8_t *ordered[QM_FFIGHT_COUNT];
    if (ok)
        ok = qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_OK;

    qm_machine *machine = NULL;
    qm_cartridge *cart = NULL;
    if (ok) {
        machine = qm_machine_create();
        cart = calloc(1, sizeof(*cart));
        if (!machine || !cart)
            ok = false;
    }
    if (ok) {
        qm_ffight_assemble(cart, ordered);
        qm_machine_install_cart(machine, cart);
        cart = NULL; /* The machine owns the installed cartridge. */
        ok = qm_machine_reset(machine);
    }
    if (!ok) {
        free(cart);
        qm_machine_destroy(machine);
        for (size_t index = 0; index < QM_FFIGHT_COUNT; ++index)
            free(buffers[index]);
        fputs("explore refused: authored fixture\n", stderr);
        return 2;
    }

    int status = run_frames(machine, set_name, QM_FFIGHT_COUNT, frames);
    qm_machine_destroy(machine);
    for (size_t index = 0; index < QM_FFIGHT_COUNT; ++index)
        free(buffers[index]);
    return status;
}

static int member_run(const char *set_name, char *arguments[], int count, unsigned frames)
{
    if (count < 1 || count > EXPLORE_MAX_MEMBERS)
        return usage();

    uint8_t *buffers[EXPLORE_MAX_MEMBERS] = {0};
    qm_ffight_member members[EXPLORE_MAX_MEMBERS];
    size_t total = 0;
    bool ok = true;

    for (int index = 0; index < count; ++index) {
        char *text = arguments[index];
        char *equals = strchr(text, '=');
        if (!equals || equals == text || equals[1] == '\0') {
            ok = false;
            break;
        }
        *equals = '\0';
        const char *name = text;
        const char *path = equals + 1;
        if (!member_name_ok(name)) {
            fputs("explore refused: invalid member name\n", stderr);
            ok = false;
            break;
        }
        size_t size = 0;
        uint8_t *data = NULL;
        if (!read_member(name, path, &data, &size)) {
            ok = false;
            break;
        }
        if (size > EXPLORE_MAX_TOTAL_BYTES ||
            total > (size_t)EXPLORE_MAX_TOTAL_BYTES - size) {
            free(data);
            fputs("explore refused: member bytes over the cap\n", stderr);
            ok = false;
            break;
        }
        total += size;
        buffers[index] = data;
        members[index] = (qm_ffight_member){name, data, size};
    }

    if (!ok) {
        for (int index = 0; index < count; ++index)
            free(buffers[index]);
        return 2;
    }

    qm_machine *machine = qm_machine_create();
    if (!machine) {
        for (int index = 0; index < count; ++index)
            free(buffers[index]);
        fputs("explore refused: machine allocation\n", stderr);
        return 2;
    }

    qm_ffight_result result =
        qm_machine_load_ffight(machine, members, (size_t)count);
    if (result != QM_FFIGHT_OK) {
        if (result == QM_FFIGHT_UNEXPECTED && (size_t)count > (size_t)QM_FFIGHT_COUNT)
            printf("explore set=%s members=%d validated=pass blocker=core-set-admission"
                   " detail=count admitted=%d\n",
                   set_name, count, (int)QM_FFIGHT_COUNT);
        else
            printf("explore set=%s members=%d validated=pass blocker=core-set-admission"
                   " detail=%s\n",
                   set_name, count, result_name(result));
        qm_machine_destroy(machine);
        for (int index = 0; index < count; ++index)
            free(buffers[index]);
        return 1;
    }

    int status = 0;
    if (!qm_machine_reset(machine)) {
        qm_run_result run = qm_machine_run_until(machine, 0);
        const char *blocker = "cpu-state";
        const char *detail = "cpu-state";
        fault_blocker(run.fault.kind, &blocker, &detail);
        printf("explore set=%s members=%d validated=pass blocker=%s detail=%s\n",
               set_name, count, blocker, detail);
        status = 1;
    } else {
        status = run_frames(machine, set_name, (size_t)count, frames);
    }
    qm_machine_destroy(machine);
    for (int index = 0; index < count; ++index)
        free(buffers[index]);
    return status;
}

int main(int argc, char **argv)
{
    bool authored = false;
    const char *name_argument = NULL;
    char *member_arguments[EXPLORE_MAX_MEMBERS];
    int member_count = 0;
    unsigned frames = EXPLORE_DEFAULT_FRAMES;

    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--authored-control") == 0) {
            authored = true;
        } else if (strcmp(argv[index], "--name") == 0) {
            if (index + 1 >= argc)
                return usage();
            name_argument = argv[++index];
        } else if (strcmp(argv[index], "--frames") == 0) {
            if (index + 1 >= argc || !parse_frames(argv[index + 1], &frames))
                return usage();
            ++index;
        } else if (strcmp(argv[index], "--member") == 0) {
            if (index + 1 >= argc || member_count >= EXPLORE_MAX_MEMBERS)
                return usage();
            member_arguments[member_count++] = argv[++index];
        } else {
            return usage();
        }
    }

    if (authored && member_count > 0)
        return usage();
    if (!authored && member_count == 0)
        return usage();

    const char *set_name = name_argument ? name_argument : (authored ? "ffight" : "unknown");
    if (!member_name_ok(set_name))
        return usage();
    if (authored)
        return authored_control(set_name, frames);
    return member_run(set_name, member_arguments, member_count, frames);
}
