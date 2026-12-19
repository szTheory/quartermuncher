/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L /* setenv */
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
    PROBE_LIMIT = 3600,
    LONG_PLAY_LIMIT = 10800,
    CONTENT_LIMIT = 0x350008, /* The prepared bundle is the largest content. */
    PRESS_LIMIT = 64,
    MARK_LIMIT = 16,
    NAME_LIMIT = 31,
    PATH_BYTES = 1024,
    /* The project's structural no-sustained-clipping bound: no more than four
     * consecutive clamped output samples, never a route-specific tolerance. */
    CLIP_RUN_LIMIT = 4,
    REFUSED = 2
};

static uint32_t screen[PIXELS];
static bool have_video;
static bool bad_video;
static bool guest_stopped;

/* The one probe record a --probe run carries back from the core. */
static char probe_line[2048];
static unsigned probe_lines;
static bool have_probe;

/* Retail content must deliver exactly one batch per call at the frame rate of
 * 167680 cycles of a 10 MHz clock and 48000 samples per second: each batch is
 * 804 or 805 frames and the cumulative total is exact. The retail acceptance
 * mode additionally requires a non-silent sample; every other mode counts only
 * the cadence. */
static bool retail_content;
static unsigned call_batches;
static uint64_t audio_samples;
static uint64_t audio_nonzero;
static int audio_peak;
static bool require_pcm;
static bool bad_audio;

/* The raw PCM stream of a --pcm-dump run: the exact interleaved stereo batch
 * the libretro frontend receives, and whether any batch failed to write in
 * full. The path is never printed. */
static FILE *pcm_dump;
static bool bad_dump;

/* The scripted presses of a route and the retro_run call being made. */
static struct {
    unsigned id;
    unsigned long first, last;
} presses[PRESS_LIMIT];
static size_t press_count;
static unsigned long run_call;

/* The declared checkpoints of a route and what a sweep found for each. */
struct mark {
    char name[NAME_LIMIT + 1];
    unsigned long frame, first, last, matched, best_frame;
    size_t best_count;
    uint32_t reference[PIXELS];
};
static struct mark marks[MARK_LIMIT];
static size_t mark_count;

static void on_log(enum retro_log_level level, const char *format, ...)
{
    (void)level;
    char line[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (strstr(line, "guest stopped")) {
        guest_stopped = true;
        fputs(line, stdout);
    }
    if (strncmp(line, "probe ", 6) == 0) {
        ++probe_lines;
        have_probe = true;
        snprintf(probe_line, sizeof(probe_line), "%s", line);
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
    /* The dump is the raw signal, written before any counting so a short write
     * is judged on the same batch the counters see. */
    if (pcm_dump && fwrite(samples, sizeof(int16_t), 2 * frames, pcm_dump) != 2 * frames)
        bad_dump = true;
    if (retail_content) {
        ++call_batches;
        bad_audio = bad_audio || (frames != 804 && frames != 805);
        audio_samples += frames;
        /* Retail acceptance counts the non-zero samples and the absolute peak;
         * the other modes keep the pacing-only rule. The absolute value stays
         * in int so a sample is never negated in place. */
        if (require_pcm) {
            for (size_t i = 0; i < 2 * frames; ++i) {
                int value = samples[i];
                audio_nonzero += value != 0;
                if (value < 0)
                    value = -value;
                if (value > audio_peak)
                    audio_peak = value;
            }
        }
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

/* Read the unsigned decimal value of one " NAME=<digits>" field of the probe
 * record. The digits must end at a delimiter, so a field cannot borrow another
 * field's value. */
static bool field_count(const char *line, const char *name, uint64_t *value)
{
    const char *at = strstr(line, name);
    if (!at)
        return false;
    at += strlen(name);
    uint64_t parsed = 0;
    size_t digits = 0;
    while (at[digits] >= '0' && at[digits] <= '9') {
        uint64_t digit = (uint64_t)(at[digits] - '0');
        if (parsed > (UINT64_MAX - digit) / 10)
            return false;
        parsed = parsed * 10 + digit;
        ++digits;
    }
    if (digits == 0 || (at[digits] != ' ' && at[digits] != '\n' && at[digits] != '\0'))
        return false;
    *value = parsed;
    return true;
}

/* Read the exactly 16-hex-digit write-order fold named by `name`. */
static bool field_order(const char *line, const char *name, uint64_t *value)
{
    const char *at = strstr(line, name);
    if (!at)
        return false;
    at += strlen(name);
    uint64_t parsed = 0;
    for (unsigned i = 0; i < 16; ++i) {
        char c = at[i];
        unsigned digit;
        if (c >= '0' && c <= '9')
            digit = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            digit = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            digit = (unsigned)(c - 'A' + 10);
        else
            return false;
        parsed = (parsed << 4) | digit;
    }
    if (at[16] != ' ' && at[16] != '\n' && at[16] != '\0')
        return false;
    *value = parsed;
    return true;
}

static int refuse(const char *reason)
{
    fprintf(stderr, "Refused: %s.\n", reason);
    return REFUSED;
}

/* The words of a "press CONTROL FIRST LAST" line. */
static bool parse_press(char *const *word, size_t words)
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
    unsigned long first, last;
    if (words != 4 || press_count == PRESS_LIMIT || !parse_count(word[2], &first) ||
        !parse_count(word[3], &last) || first < 1 || first > last || last > LONG_PLAY_LIMIT)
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

/* The words of a "mark NAME FRAME FIRST LAST" line. The name becomes part of a
 * file name, so its characters and length are limited. */
static bool parse_mark(char *const *word, size_t words)
{
    unsigned long frame, first, last;
    if (words != 5 || mark_count == MARK_LIMIT)
        return false;
    size_t length = strlen(word[1]);
    if (length == 0 || length > NAME_LIMIT ||
        strspn(word[1], "abcdefghijklmnopqrstuvwxyz0123456789-") != length)
        return false;
    for (size_t i = 0; i < mark_count; ++i) {
        if (strcmp(marks[i].name, word[1]) == 0)
            return false;
    }
    if (!parse_count(word[2], &frame) || !parse_count(word[3], &first) ||
        !parse_count(word[4], &last) || first < 1 || first > frame || frame > last ||
        last > FRAME_LIMIT)
        return false;
    struct mark *mark = &marks[mark_count++];
    memcpy(mark->name, word[1], length + 1);
    mark->frame = frame;
    mark->first = first;
    mark->last = last;
    return true;
}

/* One route line, split in place into blank- or tab-separated words as the
 * reference recipe splits it. */
static bool parse_line(char *line)
{
    char *word[6];
    size_t words = 0;
    for (char *next = strtok(line, " \t\r\n"); next && words < 6; next = strtok(NULL, " \t\r\n"))
        word[words++] = next;
    if (words == 0)
        return true;
    if (strcmp(word[0], "press") == 0)
        return parse_press(word, words);
    return strcmp(word[0], "mark") == 0 && parse_mark(word, words);
}

/* Comments and blank lines carry nothing. */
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
        else if (line[0] != '#')
            ok = parse_line(line);
    }
    if (ferror(stream))
        ok = false;
    if (fclose(stream) != 0)
        ok = false;
    return ok;
}

/* A press is first seen by the guest one call after its first frame, so a
 * press whose first frame is past a mode's run bound can never be reached and
 * is inert. The reference recipes filter their presses the same way. The parser
 * has already validated every press and mark; this only drops the unreachable
 * presses so one shared long-play route still fits a bounded mode. */
static void clip_route(unsigned long limit)
{
    size_t kept = 0;
    for (size_t i = 0; i < press_count; ++i) {
        if (presses[i].first <= limit)
            presses[kept++] = presses[i];
    }
    press_count = kept;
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

/* Whether retail audio was complete and paced after this many calls. */
static bool audio_ok(unsigned long frames)
{
    if (!retail_content ||
        (!bad_audio && audio_samples == (uint64_t)frames * 167680 * 48000 / 10000000))
        return true;
    printf("witness audio not complete and paced samples=%llu\n",
           (unsigned long long)audio_samples);
    return false;
}

static void report_audio(void)
{
    if (retail_content)
        printf("audio complete samples=%llu\n", (unsigned long long)audio_samples);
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
    clip_route(FRAME_LIMIT);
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

/* Load a 384x224 BGRA reference. Returns why it cannot be used, or NULL. */
static const char *load_reference(const char *path, uint32_t *reference)
{
    size_t size = 0;
    uint8_t *bytes = read_file(path, FRAME_BYTES, &size);
    if (!bytes || size != FRAME_BYTES) {
        free(bytes);
        return "reference has the wrong length";
    }
    bool coloured = false;
    for (size_t i = 0; i < PIXELS; ++i) {
        reference[i] = (uint32_t)bytes[4 * i] | ((uint32_t)bytes[4 * i + 1] << 8) |
                       ((uint32_t)bytes[4 * i + 2] << 16);
        coloured = coloured || reference[i] != reference[0];
    }
    free(bytes);
    return coloured ? NULL : "reference has a single colour";
}

/* Without a well formed picture every pixel differs. */
static size_t differing_pixels(const uint32_t *reference)
{
    if (!have_video || bad_video)
        return PIXELS;
    size_t differing = 0;
    for (size_t i = 0; i < PIXELS; ++i)
        differing += (screen[i] & UINT32_C(0xffffff)) != reference[i];
    return differing;
}

static int match(const char *core, const char *content, char **argv)
{
    unsigned long first, last, total, min_distinct;
    if (!parse_count(argv[1], &first) || !parse_count(argv[2], &last) ||
        !parse_count(argv[3], &total) || !parse_count(argv[4], &min_distinct))
        return refuse("expected FIRST LAST TOTAL MIN_DISTINCT as counts");
    if (total > FRAME_LIMIT)
        return refuse("more than 1789 frames");
    clip_route(FRAME_LIMIT);
    if (first < 1 || first > last || last > total)
        return refuse("window is outside 1..TOTAL");
    static uint32_t reference[PIXELS];
    const char *fault = load_reference(argv[0], reference);
    if (fault)
        return refuse(fault);

    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    unsigned long matched = 0, later_distinct = 0, best_frame = first;
    size_t best_count = PIXELS;
    for (unsigned long frame = 1; frame <= total; ++frame) {
        run_frame(&api, frame);
        size_t differing = differing_pixels(reference);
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

/* Count the route's marks that the core shows inside their windows. A guest
 * stop ends the matching and fails the sweep, but what matched before counts. */
static int sweep(const char *core, const char *content, const char *directory)
{
    clip_route(FRAME_LIMIT);
    if (mark_count == 0)
        return refuse("the route has no mark");
    for (size_t i = 0; i < mark_count; ++i) {
        struct mark *mark = &marks[i];
        char path[PATH_BYTES];
        int length = snprintf(path, sizeof(path), "%s/%s.bgra", directory, mark->name);
        if (length < 0 || (size_t)length >= sizeof(path))
            return refuse("reference path is too long");
        const char *fault = load_reference(path, mark->reference);
        if (fault)
            return refuse(fault);
        mark->matched = 0;
        mark->best_frame = mark->first;
        mark->best_count = PIXELS;
    }

    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    for (unsigned long frame = 1; frame <= FRAME_LIMIT; ++frame) {
        run_frame(&api, frame);
        for (size_t i = 0; !guest_stopped && i < mark_count; ++i) {
            struct mark *mark = &marks[i];
            if (mark->matched != 0 || frame < mark->first || frame > mark->last)
                continue;
            size_t differing = differing_pixels(mark->reference);
            if (differing < mark->best_count) {
                mark->best_count = differing;
                mark->best_frame = frame;
            }
            if (differing == 0)
                mark->matched = frame;
        }
    }
    unload(&api);

    size_t matched = 0;
    for (size_t i = 0; i < mark_count; ++i) {
        const struct mark *mark = &marks[i];
        printf("mark %s frame=%lu window=%lu-%lu ", mark->name, mark->frame, mark->first,
               mark->last);
        if (mark->matched != 0) {
            ++matched;
            printf("matched_frame=%lu\n", mark->matched);
        } else {
            printf("not_matched best_frame=%lu differing_pixels=%zu\n", mark->best_frame,
                   mark->best_count);
        }
    }
    printf("checkpoints matched=%zu declared=%zu\n", matched, mark_count);
    bool sound = audio_ok(FRAME_LIMIT);
    return matched == mark_count && !guest_stopped && !bad_video && sound ? EXIT_SUCCESS
                                                                          : EXIT_FAILURE;
}

/* Judge the one probe record against the declared field set, the run length,
 * the stop class and the structural bounds. Returns NULL when it is valid, else
 * one fixed path-free refusal sentence. */
static const char *probe_record_fault(unsigned long count, bool require_running)
{
    if (probe_lines != 1 || !have_probe)
        return "probe record is missing or repeated";
    static const char *const required[] = {
        " cpu=", " stop=", " frames=", " cycles=", " pc=", " address=",
        " opcode=", " fault=", " last_latch=", " last_irq=", " window=60",
        " pcs=", " new_pcs=", " progress=", " mode=", " iff1=", " tdeficit=", " holes_r=",
        " holes_w=", " coverage=", " sdigest=", " ym_writes=", " ym_order=",
        " ym_a=", " ym_b=", " ym_c14a=", " ym_c14b=", " ym_status=",
        " ym_a_frame=", " ym_b_frame=", " oki_writes=", " oki_order=",
        " oki_status=", " oki_status_reads=", " oki_invalids=",
        " oki_last_invalid=", " oki_first_cmd_frame=", " clip_samples=",
        " clip_run_max="
    };
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        if (!strstr(probe_line, required[i]))
            return "probe record lacks a declared field";
    }
    const char *stop = strstr(probe_line, " stop=");
    const char *fault = strstr(probe_line, " fault=");
    if (!stop || !fault)
        return "probe record lacks a declared field";
    stop += strlen(" stop=");
    /* Every count is parsed by the one checked helper: a non-numeric value must
     * refuse the record, never read as zero and pass a structural bound. */
    uint64_t pcs_value = 0;
    uint64_t new_value = 0;
    uint64_t progress_value = 0;
    uint64_t reported = 0;
    if (!field_count(probe_line, " pcs=", &pcs_value) ||
        !field_count(probe_line, " new_pcs=", &new_value) ||
        !field_count(probe_line, " progress=", &progress_value) ||
        !field_count(probe_line, " frames=", &reported))
        return "probe record has a malformed count field";
    /* The core counts completed frames, so a faulting call does not advance
     * frames=: a fault record may report fewer than the calls made, never more.
     * Every other class completes every call and must agree exactly. */
    bool fault_stop = strncmp(stop, "fault", 5) == 0;
    if (fault_stop ? reported > count : reported != count)
        return "probe record frames disagree with the run";
    /* A mode that asserts the retail class requires a completed, running run. */
    if (require_running && (fault_stop || strncmp(stop, "running", 7) != 0))
        return "probe record is not running";
    if (strncmp(stop, "waiting", 7) == 0) {
        if (new_value != 0 || progress_value != 0 || pcs_value > 64)
            return "probe waiting class contradicts its counts";
    } else if (fault_stop) {
        if (strncmp(fault + strlen(" fault="), "none", 4) == 0)
            return "probe fault class lacks a fault";
    } else if (strncmp(stop, "running", 7) != 0) {
        return "probe record has an unknown stop class";
    }
    /* The tracked T-state deficit excludes the 13-cycle IM 1 acceptance, so it
     * measures instruction overshoot only and must stay below 24 T-states. */
    const char *tdeficit = strstr(probe_line, " tdeficit=");
    char *end = NULL;
    unsigned long deficit = tdeficit ? strtoul(tdeficit + strlen(" tdeficit="), &end, 10) : 0;
    if (!tdeficit || end == tdeficit + strlen(" tdeficit="))
        return "probe record lacks a declared field";
    if (deficit >= 24)
        return "probe T-state deficit exceeds its bound";
    /* The YM and OKI fields are bounded counts, never free text: each parses as
     * an unsigned decimal, the first-read frames stay inside the run, and each
     * write-order fold is exactly 16 hexadecimal digits. */
    static const char *const counts[] = {
        " ym_writes=", " ym_a=", " ym_b=", " ym_c14a=", " ym_c14b=",
        " ym_status=", " ym_a_frame=", " ym_b_frame="
    };
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
        uint64_t unused;
        if (!field_count(probe_line, counts[i], &unused))
            return "probe YM count is missing or malformed";
    }
    static const char *const oki_counts[] = {
        " oki_writes=", " oki_status=", " oki_status_reads=", " oki_invalids=",
        " oki_last_invalid=", " oki_first_cmd_frame=", " clip_samples=",
        " clip_run_max="
    };
    for (size_t i = 0; i < sizeof(oki_counts) / sizeof(oki_counts[0]); ++i) {
        uint64_t unused;
        if (!field_count(probe_line, oki_counts[i], &unused))
            return "probe OKI count is missing or malformed";
    }
    uint64_t frame_a, frame_b, order;
    if (!field_count(probe_line, " ym_a_frame=", &frame_a) ||
        !field_count(probe_line, " ym_b_frame=", &frame_b))
        return "probe YM count is missing or malformed";
    if (frame_a > reported || frame_b > reported)
        return "probe timer frame is outside the run";
    if (!field_order(probe_line, " ym_order=", &order))
        return "probe YM write order is missing or malformed";
    (void)order; /* Presence and shape are the witness's concern; the fold's
                  * value is judged against the reference in the probe record. */
    uint64_t oki_order, oki_frame, clip_run;
    if (!field_order(probe_line, " oki_order=", &oki_order))
        return "probe OKI write order is missing or malformed";
    (void)oki_order;
    if (!field_count(probe_line, " oki_first_cmd_frame=", &oki_frame))
        return "probe OKI count is missing or malformed";
    if (oki_frame > reported)
        return "probe OKI first command frame is outside the run";
    if (!field_count(probe_line, " clip_run_max=", &clip_run))
        return "probe OKI count is missing or malformed";
    if (clip_run > (uint64_t)CLIP_RUN_LIMIT)
        return "probe clip run exceeds the structural bound";
    return NULL;
}

/* Set QM_PROBE to a value, or clear it with "". POSIX has setenv/unsetenv;
 * the Windows CRT has neither, so it uses _putenv_s, which removes a variable
 * when its value is empty. Both return 0 on success. */
static int set_probe_env(const char *value)
{
#ifdef _WIN32
    return _putenv_s("QM_PROBE", value);
#else
    return value[0] ? setenv("QM_PROBE", value, 1) : unsetenv("QM_PROBE");
#endif
}

/* Run the declared probe bound and judge its one record: every declared field
 * is present, the frames agree with the run, and the class fits its counts. */
static int probe(const char *core, const char *content, const char *frame_text)
{
    unsigned long count;
    if (!parse_count(frame_text, &count) || count < 1 || count > PROBE_LIMIT)
        return refuse("probe frame is outside 1..3600");
    if (set_probe_env("1") != 0)
        return refuse("probe environment could not be set");
    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    for (unsigned long frame = 1; frame <= count; ++frame)
        run_frame(&api, frame);
    unload(&api);
    const char *reason = probe_record_fault(count, false);
    if (reason)
        return refuse(reason);
    fputs(probe_line, stdout);
    return EXIT_SUCCESS;
}

/* The long-play half of the probe: the same record validation, but the run may
 * reach the declared long-play bound. The record is printed before it is judged
 * so an over-bound or faulting run stays observable. A fault is evidence, not a
 * tool failure; a waiting class means the route did not hold through the bound. */
static int long_probe(const char *core, const char *content, const char *frame_text)
{
    unsigned long count;
    if (!parse_count(frame_text, &count) || count < 1 || count > LONG_PLAY_LIMIT)
        return refuse("long probe frame is outside 1..10800");
    if (set_probe_env("1") != 0)
        return refuse("long probe environment could not be set");
    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    for (unsigned long frame = 1; frame <= count; ++frame)
        run_frame(&api, frame);
    unload(&api);
    if (have_probe)
        fputs(probe_line, stdout);
    const char *reason = probe_record_fault(count, false);
    if (reason)
        return refuse(reason);
    const char *stop = strstr(probe_line, " stop=");
    if (stop && strncmp(stop + strlen(" stop="), "waiting", 7) == 0)
        return refuse("long probe did not hold through the bound");
    return EXIT_SUCCESS;
}

/* The retail half of the probe: the same record validation, but the run must be
 * a completed, running, paced, non-silent retail run. The received line and the
 * PCM counts are printed before any validation so an over-bound clip run's
 * counters stay observable. */
static int probe_retail(const char *core, const char *content, const char *frame_text)
{
    unsigned long count;
    if (!parse_count(frame_text, &count) || count < 1 || count > PROBE_LIMIT)
        return refuse("retail probe frame is outside 1..3600");
    if (set_probe_env("1") != 0)
        return refuse("probe environment could not be set");
    require_pcm = true;
    struct abi api;
    int status = load(&api, core, content);
    if (status != 0)
        return status;
    if (!retail_content) {
        unload(&api);
        return refuse("retail probe did not run to the declared end");
    }
    for (unsigned long frame = 1; frame <= count; ++frame)
        run_frame(&api, frame);
    unload(&api);
    if (have_probe)
        fputs(probe_line, stdout);
    printf("pcm samples=%llu nonzero=%llu peak=%d\n",
           (unsigned long long)audio_samples, (unsigned long long)audio_nonzero,
           audio_peak);
    /* Audio completeness is judged before the record, so an unpaced stand-in is
     * refused for its audio rather than for a missing line. Silence is judged
     * last so a waiting or fault run keeps its declared record refusal. */
    if (!audio_ok(count))
        return refuse("retail audio is not complete and paced");
    if (probe_record_fault(count, true) != NULL)
        return refuse("retail probe did not run to the declared end");
    if (audio_nonzero == 0)
        return refuse("retail audio is silent");
    return EXIT_SUCCESS;
}

/* Dump the core's exact libretro PCM for a bounded retail run. The mode reuses
 * probe_retail's validation order, but every file operation is checked and the
 * record line holds counts only: the path is an argument, never printed. */
static int pcm_dump_mode(const char *core, const char *content, const char *frame_text,
                         const char *path)
{
    unsigned long count;
    if (!parse_count(frame_text, &count) || count < 1 || count > PROBE_LIMIT)
        return refuse("pcm dump frame is outside 1..3600");
    if (set_probe_env("1") != 0)
        return refuse("pcm dump environment could not be set");
    require_pcm = true;
    pcm_dump = fopen(path, "wb");
    if (!pcm_dump)
        return refuse("pcm dump could not be opened");
    struct abi api;
    int status = load(&api, core, content);
    if (status != 0) {
        fclose(pcm_dump);
        pcm_dump = NULL;
        return status;
    }
    if (!retail_content) {
        fclose(pcm_dump);
        pcm_dump = NULL;
        unload(&api);
        return refuse("pcm dump did not run to the declared end");
    }
    for (unsigned long frame = 1; frame <= count; ++frame)
        run_frame(&api, frame);
    unload(&api);
    bool closed = fclose(pcm_dump) == 0;
    pcm_dump = NULL;
    if (bad_dump || !closed)
        return refuse("pcm dump could not be written");
    /* The same order probe_retail uses: pacing, then the record, then silence. */
    if (!audio_ok(count))
        return refuse("retail audio is not complete and paced");
    if (probe_record_fault(count, true) != NULL)
        return refuse("retail probe did not run to the declared end");
    if (audio_nonzero == 0)
        return refuse("retail audio is silent");
    printf("pcm-dump frames=%lu samples=%llu nonzero=%llu peak=%d bytes=%llu\n", count,
           (unsigned long long)audio_samples, (unsigned long long)audio_nonzero, audio_peak,
           (unsigned long long)(audio_samples * 4));
    return EXIT_SUCCESS;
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
    if (argc == 5 && strcmp(argv[3], "--probe") == 0)
        return probe(argv[1], argv[2], argv[4]);
    if (argc == 5 && strcmp(argv[3], "--probe-retail") == 0)
        return probe_retail(argv[1], argv[2], argv[4]);
    if (argc == 5 && strcmp(argv[3], "--probe-long") == 0)
        return long_probe(argv[1], argv[2], argv[4]);
    if (argc == 6 && strcmp(argv[3], "--capture") == 0)
        return capture(argv[1], argv[2], argv[4], argv[5]);
    if (argc == 6 && strcmp(argv[3], "--pcm-dump") == 0)
        return pcm_dump_mode(argv[1], argv[2], argv[4], argv[5]);
    if (argc == 9 && strcmp(argv[3], "--match") == 0)
        return match(argv[1], argv[2], argv + 4);
    if (argc == 5 && strcmp(argv[3], "--sweep") == 0)
        return sweep(argv[1], argv[2], argv[4]);
    fputs("usage: qm-witness CORE CONTENT [--route FILE] --capture FRAME OUT\n"
          "       qm-witness CORE CONTENT [--route FILE] --pcm-dump FRAMES OUT\n"
          "       qm-witness CORE CONTENT [--route FILE] --probe FRAMES\n"
          "       qm-witness CORE CONTENT [--route FILE] --probe-retail FRAMES\n"
          "       qm-witness CORE CONTENT [--route FILE] --probe-long FRAMES\n"
          "       qm-witness CORE CONTENT [--route FILE] --match REF FIRST LAST TOTAL MIN_DISTINCT\n"
          "       qm-witness CORE CONTENT --route FILE --sweep REFDIR\n",
          stderr);
    return REFUSED;
}
