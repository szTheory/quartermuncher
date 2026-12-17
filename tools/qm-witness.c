/* SPDX-License-Identifier: Apache-2.0 */
/* Judge a core, loaded through the libretro ABI, against one private frame. */
#include "libretro.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    WIDTH = 384,
    HEIGHT = 224,
    PIXELS = WIDTH * HEIGHT,
    FRAME_BYTES = PIXELS * 4,
    FRAME_LIMIT = 1789,
    CONTENT_LIMIT = 0x350008, /* The prepared bundle is the largest content. */
    PRESS_LIMIT = 64,
    REFUSED = 2
};

static uint32_t screen[PIXELS];
static bool have_video;
static bool bad_video;
static bool guest_stopped;

/* Retail content must deliver one batch of silence per call, at the frame
 * rate of 167680 cycles of a 10 MHz clock and 48000 samples per second. */
static bool retail_content;
static unsigned call_batches;
static uint64_t audio_samples;
static bool bad_audio;

/* The scripted presses of a route and the retro_run call being made. */
static struct {
    unsigned id;
    unsigned long first, last;
} presses[PRESS_LIMIT];
static size_t press_count;
static unsigned long run_call;

static void on_log(enum retro_log_level level, const char *format, ...)
{
    (void)level;
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (strstr(line, "guest stopped")) {
        guest_stopped = true;
        fputs(line, stdout);
    }
}

static bool frontend(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT)
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        ((struct retro_log_callback *)data)->log = on_log;
        return true;
    }
    return command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS;
}

static void on_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    if (!data)
        return; /* A repeated frame keeps the previous pixels. */
    if (width != WIDTH || height != HEIGHT || pitch < WIDTH * sizeof(uint32_t)) {
        bad_video = true;
        return;
    }
    for (size_t y = 0; y < HEIGHT; ++y)
        memcpy(screen + y * WIDTH, (const uint8_t *)data + y * pitch,
               WIDTH * sizeof(uint32_t));
    have_video = true;
}

static size_t on_audio(const int16_t *samples, size_t frames)
{
    if (retail_content) {
        ++call_batches;
        bad_audio = bad_audio || (frames != 804 && frames != 805);
        for (size_t i = 0; !bad_audio && i < 2 * frames; ++i)
            bad_audio = samples[i] != 0;
        audio_samples += frames;
    }
    return frames;
}

static void on_sample(int16_t left, int16_t right)
{
    (void)left;
    (void)right;
    bad_audio = true; /* Retail audio comes in batches. */
}

static void on_poll(void) {}

/* A route frame is first seen by the guest one call later: call N uses the
 * entry for frame N-1. */
static int16_t on_input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port != 0 || device != RETRO_DEVICE_JOYPAD || index != 0)
        return 0;
    for (size_t i = 0; i < press_count; ++i) {
        if (presses[i].id == id && run_call > presses[i].first &&
            run_call - 1 <= presses[i].last)
            return 1;
    }
    return 0;
}

struct abi {
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void (*init)(void);
    void (*deinit)(void);
    void (*run)(void);
};

static bool link_core(struct abi *api, const char *path)
{
    void *module = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!module)
        return false;
    /* POSIX supplies an address convertible to a function pointer via dlsym. */
#define LINK(member) do { \
        void *symbol = dlsym(module, "retro_" #member); \
        if (!symbol || sizeof(symbol) != sizeof(api->member)) \
            return false; \
        memcpy(&api->member, &symbol, sizeof(api->member)); \
    } while (0)
    LINK(set_environment);
    LINK(set_video_refresh);
    LINK(set_audio_sample);
    LINK(set_audio_sample_batch);
    LINK(set_input_poll);
    LINK(set_input_state);
    LINK(load_game);
    LINK(unload_game);
    LINK(init);
    LINK(deinit);
    LINK(run);
#undef LINK
    return true;
}

/* Read a whole file of 1..limit bytes. The caller frees it. */
static uint8_t *read_file(const char *path, size_t limit, size_t *size)
{
    FILE *stream = fopen(path, "rb");
    if (!stream)
        return NULL;
    uint8_t *bytes = malloc(limit + 1);
    size_t count = bytes ? fread(bytes, 1, limit + 1, stream) : 0;
    bool ok = count > 0 && count <= limit && !ferror(stream);
    if (fclose(stream) != 0)
        ok = false;
    if (!ok) {
        free(bytes);
        return NULL;
    }
    *size = count;
    return bytes;
}

static bool parse_count(const char *text, unsigned long *value)
{
    size_t length = strlen(text);
    if (length == 0 || length > 6 || strspn(text, "0123456789") != length)
        return false;
    *value = strtoul(text, NULL, 10);
    return true;
}

static int refuse(const char *reason)
{
    fprintf(stderr, "Refused: %s.\n", reason);
    return REFUSED;
}

/* One "press CONTROL FIRST LAST" line, split in place. */
static bool parse_press(char *line)
{
    static const struct {
        const char *name;
        unsigned id;
    } controls[] = {
        {"coin", RETRO_DEVICE_ID_JOYPAD_SELECT}, {"start", RETRO_DEVICE_ID_JOYPAD_START},
        {"b1", RETRO_DEVICE_ID_JOYPAD_B},        {"b2", RETRO_DEVICE_ID_JOYPAD_A},
        {"up", RETRO_DEVICE_ID_JOYPAD_UP},       {"down", RETRO_DEVICE_ID_JOYPAD_DOWN},
        {"left", RETRO_DEVICE_ID_JOYPAD_LEFT},   {"right", RETRO_DEVICE_ID_JOYPAD_RIGHT}
    };
    const char *word[5];
    size_t words = 0;
    for (char *next = strtok(line, " \t\r\n"); next && words < 5; next = strtok(NULL, " \t\r\n"))
        word[words++] = next;
    unsigned long first, last;
    if (words != 4 || strcmp(word[0], "press") != 0 || press_count == PRESS_LIMIT ||
        !parse_count(word[2], &first) || !parse_count(word[3], &last) || first < 1 ||
        first > last || last > FRAME_LIMIT)
        return false;
    for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
        if (strcmp(word[1], controls[i].name) != 0)
            continue;
        presses[press_count].id = controls[i].id;
        presses[press_count].first = first;
        presses[press_count].last = last;
        ++press_count;
        return true;
    }
    return false;
}

/* Comments, blank lines and mark lines carry no input. */
static bool read_route(const char *path)
{
    FILE *stream = fopen(path, "r");
    if (!stream)
        return false;
    char line[256];
    bool ok = true;
    while (ok && fgets(line, sizeof(line), stream)) {
        if (!strchr(line, '\n') && !feof(stream))
            ok = false; /* The line does not fit. */
        else if (line[0] != '#' && strncmp(line, "mark ", 5) != 0 &&
                 line[strspn(line, " \t\r\n")] != '\0')
            ok = parse_press(line);
    }
    if (ferror(stream))
        ok = false;
    if (fclose(stream) != 0)
        ok = false;
    return ok;
}

static int load(struct abi *api, const char *core, const char *content)
{
    if (!link_core(api, core))
        return refuse("core could not be loaded");
    size_t size = 0;
    uint8_t *bytes = read_file(content, CONTENT_LIMIT, &size);
    if (!bytes)
        return refuse("content is unreadable or out of bounds");
    api->set_environment(frontend);
    api->set_video_refresh(on_video);
    api->set_audio_sample(on_sample);
    api->set_audio_sample_batch(on_audio);
    api->set_input_poll(on_poll);
    api->set_input_state(on_input);
    api->init();
    retail_content = size >= 4 && memcmp(bytes, "QMFF", 4) == 0;
    struct retro_game_info game = {.path = content, .data = bytes, .size = size};
    bool loaded = api->load_game(&game);
    free(bytes);
    if (!loaded) {
        api->deinit();
        return refuse("the core refused the content");
    }
    return 0;
}

/* One retro_run call, numbered from 1. */
static void run_frame(const struct abi *api, unsigned long frame)
{
    run_call = frame;
    call_batches = 0;
    api->run();
    bad_audio = bad_audio || (retail_content && call_batches != 1);
}

/* Whether retail audio was silent and complete after this many calls. */
static bool audio_ok(unsigned long frames)
{
    if (!retail_content ||
        (!bad_audio && audio_samples == (uint64_t)frames * 167680 * 48000 / 10000000))
        return true;
    printf("witness audio not silent and complete samples=%llu\n",
           (unsigned long long)audio_samples);
    return false;
}

static void report_audio(void)
{
    if (retail_content)
        printf("audio silent samples=%llu\n", (unsigned long long)audio_samples);
}

static void unload(const struct abi *api)
{
    api->unload_game();
    api->deinit();
}

static bool write_capture(const char *path)
{
    FILE *stream = fopen(path, "wb");
    if (!stream)
        return false;
    bool ok = true;
    for (size_t i = 0; ok && i < PIXELS; ++i) {
        const uint8_t bgra[4] = {(uint8_t)screen[i], (uint8_t)(screen[i] >> 8),
                                 (uint8_t)(screen[i] >> 16), 0xff};
        ok = fwrite(bgra, 1, sizeof(bgra), stream) == sizeof(bgra);
    }
    if (fclose(stream) != 0)
        ok = false;
    return ok;
}

static int capture(const char *core, const char *content, const char *frame_text,
                   const char *output)
{
    unsigned long target;
    if (!parse_count(frame_text, &target) || target < 1 || target > FRAME_LIMIT)
        return refuse("capture frame is outside 1..1789");
    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    for (unsigned long frame = 1; frame <= target; ++frame)
        run_frame(&api, frame);
    bool ok = have_video && !bad_video && !guest_stopped && write_capture(output);
    unload(&api);
    if (!audio_ok(target))
        return EXIT_FAILURE;
    if (!ok) {
        puts("capture failed");
        return EXIT_FAILURE;
    }
    printf("captured frame=%lu\n", target);
    report_audio();
    return EXIT_SUCCESS;
}

static int match(const char *core, const char *content, char **argv)
{
    unsigned long first, last, total, min_distinct;
    if (!parse_count(argv[1], &first) || !parse_count(argv[2], &last) ||
        !parse_count(argv[3], &total) || !parse_count(argv[4], &min_distinct))
        return refuse("expected FIRST LAST TOTAL MIN_DISTINCT as counts");
    if (total > FRAME_LIMIT)
        return refuse("more than 1789 frames");
    if (first < 1 || first > last || last > total)
        return refuse("window is outside 1..TOTAL");
    size_t size = 0;
    uint8_t *bytes = read_file(argv[0], FRAME_BYTES, &size);
    if (!bytes || size != FRAME_BYTES) {
        free(bytes);
        return refuse("reference has the wrong length");
    }
    static uint32_t reference[PIXELS];
    bool coloured = false;
    for (size_t i = 0; i < PIXELS; ++i) {
        reference[i] = (uint32_t)bytes[4 * i] | ((uint32_t)bytes[4 * i + 1] << 8) |
                       ((uint32_t)bytes[4 * i + 2] << 16);
        coloured = coloured || reference[i] != reference[0];
    }
    free(bytes);
    if (!coloured)
        return refuse("reference has a single colour");

    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    unsigned long matched = 0, later_distinct = 0, best_frame = first;
    size_t best_count = PIXELS;
    for (unsigned long frame = 1; frame <= total; ++frame) {
        run_frame(&api, frame);
        size_t differing = 0;
        for (size_t i = 0; i < PIXELS; ++i)
            differing += (screen[i] & UINT32_C(0xffffff)) != reference[i];
        if (!have_video || bad_video)
            differing = PIXELS;
        if (matched != 0) {
            later_distinct += differing != 0;
        } else if (frame >= first && frame <= last) {
            if (differing < best_count) {
                best_count = differing;
                best_frame = frame;
            }
            if (differing == 0)
                matched = frame;
        }
    }
    unload(&api);
    if (!audio_ok(total))
        return EXIT_FAILURE;
    if (matched != 0 && !guest_stopped && !bad_video && later_distinct >= min_distinct) {
        printf("witness matched frame=%lu later_distinct=%lu\n", matched, later_distinct);
        report_audio();
        return EXIT_SUCCESS;
    }
    printf("witness not matched best_frame=%lu differing_pixels=%zu\n", best_frame, best_count);
    return EXIT_FAILURE;
}

int main(int argc, char **argv)
{
    if (argc >= 5 && strcmp(argv[3], "--route") == 0) {
        if (!read_route(argv[4]))
            return refuse("bad route file");
        argv[4] = argv[2];
        argv[3] = argv[1];
        argv += 2;
        argc -= 2;
    }
    if (argc == 6 && strcmp(argv[3], "--capture") == 0)
        return capture(argv[1], argv[2], argv[4], argv[5]);
    if (argc == 9 && strcmp(argv[3], "--match") == 0)
        return match(argv[1], argv[2], argv + 4);
    fputs("usage: qm-witness CORE CONTENT [--route FILE] --capture FRAME OUT\n"
          "       qm-witness CORE CONTENT [--route FILE] --match REF FIRST LAST TOTAL MIN_DISTINCT\n",
          stderr);
    return REFUSED;
}
