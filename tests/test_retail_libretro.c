/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L /* setenv */
/* The retail input and video path through the libretro adapter, on authored
 * content. The adapter object is built with its retail bundle loader renamed to
 * qm_test_load_retail, which installs one of the programs below. Each program
 * shows one guest input word as the background colour. Retail frames also carry
 * silence at the frame rate. */
#include "libretro.h"
#include "phase2_fixture.h"
#include "qm_ffight.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

qm_ffight_result qm_test_load_retail(qm_machine *machine, const void *data, size_t size);

enum { PLAYERS_WORD = 0x0000, SYSTEM_WORD = 0x0018, NO_LOCKOUT_WRITE = -1 };
enum { SHAPE_READ, SHAPE_STOP, SHAPE_SPIN, SHAPE_LOOP };

static unsigned input_word; /* Low half of the address the program reads. */
static int lockout_write;   /* Word stored at 0x800030 first, if any. */
static bool stopping;       /* The program ends in an illegal instruction. */
static int program_shape;   /* SHAPE_READ unless a probe-class test overrides it. */
static bool sound_bearing;  /* Plant the minimal OKI start program for one load. */

static size_t put_words(uint8_t *program, size_t at, const uint16_t *words, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        program[at++] = (uint8_t)(words[i] >> 8);
        program[at++] = (uint8_t)words[i];
    }
    return at;
}

#define PUT(...) do { \
        static const uint16_t words_[] = {__VA_ARGS__}; \
        at = put_words(cart->program, at, words_, sizeof(words_) / sizeof(words_[0])); \
    } while (0)

qm_ffight_result qm_test_load_retail(qm_machine *machine, const void *data, size_t size)
{
    (void)data;
    (void)size;
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    if (!cart)
        return QM_FFIGHT_MEMORY;
    size_t at = 0;
    PUT(0x00ff, 0x8000, 0x0000, 0x0008); /* Stack and entry. */
    PUT(0x33fc, 0x0020, 0x0080, 0x016a); /* Copy palette page 5 only. */
    if (lockout_write != NO_LOCKOUT_WRITE) {
        const uint16_t store[] = {0x33fc, (uint16_t)lockout_write, 0x0080, 0x0030};
        at = put_words(cart->program, at, store, 4);
    }
    const uint16_t read[] = {0x3039, 0x0080, (uint16_t)input_word}; /* Loop. */
    at = put_words(cart->program, at, read, 3);
    PUT(0x33c0, 0x0090, 0xc3fe);         /* The background entry of page 5. */
    PUT(0x33fc, 0x90c0, 0x0080, 0x010a); /* Copy the palette. */
    if (program_shape == SHAPE_STOP) {
        PUT(0x4e72, 0x2700); /* STOP #$2700: interrupts stay masked. */
        PUT(0x60fe);         /* BRA.s *: a trap-free fallback if one resumes. */
    } else if (program_shape == SHAPE_SPIN) {
        for (unsigned i = 0; i < 5; ++i)
            PUT(0x4e71);     /* NOP. */
        PUT(0x60f4);         /* BRA.s back over the five NOPs. */
    } else if (program_shape == SHAPE_LOOP) {
        /* BRA.s *: a running guest whose frame-boundary PC never moves. The
         * probe must not classify it as waiting from the PC ring alone. */
        PUT(0x60fe);
    } else if (stopping) {
        PUT(0x4afc);         /* ILLEGAL. */
    } else {
        PUT(0x60ea);         /* Back to the read. */
    }
    cart->program_size = 0x100;
    cart->cps_startup = true;
    cart->cps_b_04 = true;
    if (sound_bearing) {
        /* Select sample 0, start voice 0 at volume 0, then halt; entry 0 has a
         * 24-bit big-endian start of 16 and stop of 79 over non-zero data. */
        size_t z80_pc = 0;
        p2_z80_write(cart->z80, &z80_pc, 0xf002, 0x80);
        p2_z80_write(cart->z80, &z80_pc, 0xf002, 0x10);
        cart->z80[z80_pc++] = 0x76;
        cart->samples[2] = 16;
        cart->samples[5] = 79;
        for (size_t i = 16; i < 80; ++i)
            cart->samples[i] = (i & 4u) != 0u ? 0x99 : 0x11;
        sound_bearing = false;
    }
    qm_machine_install_cart(machine, cart);
    return QM_FFIGHT_OK;
}

static unsigned pad[2];
static unsigned videos;
static unsigned polls;
static unsigned errors;
static uint32_t pixel;
static bool blank;
static char error_log[256];
/* The probe line now carries the YM timer/status fields and the OKI/clip
 * fields after sdigest. */
static char probe_log[2048];
static unsigned probe_lines;
static bool have_probe;
static unsigned batches;
static uint64_t frames_run; /* Since the last load or reset. */
static uint64_t samples_run;
static bool nonzero_pcm;
static unsigned nonzero_frames; /* Non-silent frames in the sound-bearing run. */
static size_t batch_size;
static const struct retro_input_descriptor *descriptors; /* Borrowed from the core. */
static unsigned polled_ids[2]; /* One bit per id polled on each port. */

static size_t on_audio(const int16_t *samples, size_t frames)
{
    for (size_t i = 0; i < 2 * frames; ++i)
        nonzero_pcm = nonzero_pcm || samples[i] != 0;
    batch_size = frames;
    ++batches;
    return frames;
}

static void on_log(enum retro_log_level level, const char *format, ...)
{
    /* The probe line grew with the YM timer/status and OKI/clip fields. */
    char line[2048] = {0};
    va_list args;
    va_start(args, format);
    if (level == RETRO_LOG_ERROR)
        vsnprintf(error_log, sizeof(error_log), format, args);
    else
        vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (level == RETRO_LOG_ERROR) {
        ++errors;
        return;
    }
    if (strncmp(line, "probe ", 6) == 0) {
        ++probe_lines;
        have_probe = true;
        snprintf(probe_log, sizeof(probe_log), "%s", line);
    }
}

static bool frontend(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        ((struct retro_log_callback *)data)->log = on_log;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS) {
        descriptors = data;
        return true;
    }
    return command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT;
}

static void on_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    assert(data && width == 384 && height == 224 && pitch == width * sizeof(uint32_t));
    const uint32_t *pixels = data;
    pixel = pixels[0];
    blank = true;
    for (size_t i = 0; i < (size_t)width * height; ++i)
        blank = blank && pixels[i] == 0;
    ++videos;
}

static void on_poll(void) { ++polls; }

static int16_t on_input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    assert(port < 2 && device == RETRO_DEVICE_JOYPAD && index == 0 && id < 16);
    polled_ids[port] |= 1u << id;
    return (pad[port] & (1u << id)) != 0u;
}

static void load(unsigned word, int lockout, bool stop)
{
    input_word = word;
    lockout_write = lockout;
    stopping = stop;
    struct retro_game_info game = {.data = qm_ffight_bundle_header,
                                   .size = QM_FFIGHT_BUNDLE_HEADER_SIZE};
    assert(retro_load_game(&game));
    frames_run = samples_run = 0;
}

/* Load the retail cartridge with the minimal OKI start program planted; the
 * loader clears the flag as it builds the cartridge. */
static void load_sound(void)
{
    sound_bearing = true;
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    sound_bearing = false;
}

/* Load a program of the requested shape; the adapter reads the shape once,
 * while building the cartridge, so it is restored immediately. */
static void load_shape(int shape)
{
    program_shape = shape;
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    program_shape = SHAPE_READ;
}

static void reset(void)
{
    retro_reset();
    frames_run = samples_run = 0;
}

/* One frame with one control held, or none when the mask is zero. */
static void step(unsigned port, unsigned mask)
{
    unsigned total = videos + 1;
    unsigned polled = polls + 1;
    pad[0] = pad[1] = 0;
    pad[port] = mask;
    unsigned batch = batches + 1;
    nonzero_pcm = false;
    retro_run();
    assert(videos == total && polls == polled && batches == batch);
    assert(!nonzero_pcm && (batch_size == 804 || batch_size == 805));
    samples_run += batch_size;
    ++frames_run;
    assert(samples_run == frames_run * 167680 * 48000 / 10000000);
}

/* One frame of the sound-bearing cartridge: the same batch and cumulative
 * assertions as step, but it records whether the frame was non-silent instead
 * of requiring silence. */
static void step_sound(unsigned port, unsigned mask)
{
    unsigned total = videos + 1;
    unsigned polled = polls + 1;
    pad[0] = pad[1] = 0;
    pad[port] = mask;
    unsigned batch = batches + 1;
    nonzero_pcm = false;
    retro_run();
    assert(videos == total && polls == polled && batches == batch);
    assert(batch_size == 804 || batch_size == 805);
    if (nonzero_pcm)
        ++nonzero_frames;
    samples_run += batch_size;
    ++frames_run;
    assert(samples_run == frames_run * 167680 * 48000 / 10000000);
}

/* The colour the palette copy makes of one guest word: a brightness nibble
 * scales the red, green and blue nibbles. */
static uint32_t colour(uint16_t word)
{
    uint32_t gain = 15u + 2u * (uint32_t)(word >> 12);
    uint32_t red = ((word >> 8) & 15u) * 17u * gain / 45u;
    uint32_t green = ((word >> 4) & 15u) * 17u * gain / 45u;
    uint32_t blue = (word & 15u) * 17u * gain / 45u;
    return (red << 16) | (green << 8) | blue;
}

typedef struct {
    unsigned port;
    unsigned id;
    uint16_t word; /* The guest word while only this control is held. */
} control;

static const control player_controls[] = {
    {0, RETRO_DEVICE_ID_JOYPAD_RIGHT, 0xfffe}, {0, RETRO_DEVICE_ID_JOYPAD_LEFT, 0xfffd},
    {0, RETRO_DEVICE_ID_JOYPAD_DOWN, 0xfffb},  {0, RETRO_DEVICE_ID_JOYPAD_UP, 0xfff7},
    {0, RETRO_DEVICE_ID_JOYPAD_B, 0xffef},     {0, RETRO_DEVICE_ID_JOYPAD_A, 0xffdf},
    {0, RETRO_DEVICE_ID_JOYPAD_Y, 0xffbf},
    {1, RETRO_DEVICE_ID_JOYPAD_RIGHT, 0xfeff}, {1, RETRO_DEVICE_ID_JOYPAD_LEFT, 0xfdff},
    {1, RETRO_DEVICE_ID_JOYPAD_DOWN, 0xfbff},  {1, RETRO_DEVICE_ID_JOYPAD_UP, 0xf7ff},
    {1, RETRO_DEVICE_ID_JOYPAD_B, 0xefff},     {1, RETRO_DEVICE_ID_JOYPAD_A, 0xdfff},
    {1, RETRO_DEVICE_ID_JOYPAD_Y, 0xbfff}
};

static const control system_controls[] = {
    {0, RETRO_DEVICE_ID_JOYPAD_SELECT, 0xfeff}, {1, RETRO_DEVICE_ID_JOYPAD_SELECT, 0xfdff},
    {0, RETRO_DEVICE_ID_JOYPAD_START, 0xefff},  {1, RETRO_DEVICE_ID_JOYPAD_START, 0xdfff}
};

static void check_controls(unsigned word, const control *controls, size_t count)
{
    load(word, NO_LOCKOUT_WRITE, false);
    for (unsigned pass = 0; pass < 2; ++pass) {
        step(0, 0);
        assert(pixel == 0xffffff);
        for (size_t i = 0; i < count; ++i) {
            step(controls[i].port, 1u << controls[i].id);
            assert(pixel == colour(controls[i].word));
            step(controls[i].port, 0);
            assert(pixel == 0xffffff);
        }
        reset();
    }
}

static bool described(unsigned port, unsigned id)
{
    for (const struct retro_input_descriptor *d = descriptors; d->description; ++d)
        if (d->port == port && d->device == RETRO_DEVICE_JOYPAD && d->index == 0 && d->id == id)
            return true;
    return false;
}

/* A frontend can only list and remap what the core describes, so every input
 * the core polls on either port has a descriptor. */
static void check_descriptors(void)
{
    descriptors = NULL;
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    assert(descriptors);
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    retro_set_controller_port_device(1, RETRO_DEVICE_JOYPAD);
    polled_ids[0] = polled_ids[1] = 0;
    step(0, 0);
    for (unsigned port = 0; port < 2; ++port) {
        assert(polled_ids[port] != 0);
        for (unsigned id = 0; id < 16; ++id)
            assert((polled_ids[port] & (1u << id)) == 0u || described(port, id));
    }
}

/* One batch per call with the exact total, over several hundred frames and
 * again after a reset. */
static void check_silence(void)
{
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < 400; ++i)
            step(0, 0);
        reset();
    }
}

/* Play the authored diagnostic until it sounds, then load retail content. */
static void check_silence_after_diagnostic(void)
{
    uint8_t *fixture = phase2_fixture_make(0);
    assert(fixture);
    struct retro_game_info game = {.data = fixture, .size = PHASE2_BYTES};
    assert(retro_load_game(&game));
    free(fixture);
    bool sounded = false;
    for (unsigned i = 0; i < 3; ++i) {
        pad[0] = 1u << (i < 2 ? RETRO_DEVICE_ID_JOYPAD_SELECT : RETRO_DEVICE_ID_JOYPAD_START);
        nonzero_pcm = false;
        retro_run();
        sounded = sounded || nonzero_pcm;
    }
    assert(sounded);
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    step(0, 0);
    step(0, 0);
}

/* The sound-bearing retail cartridge is non-silent at least once through the
 * adapter, and the zero-content cartridge loaded afterwards is silent again. */
static void check_sound(void)
{
    nonzero_frames = 0;
    load_sound();
    for (unsigned i = 0; i < 20; ++i)
        step_sound(0, 0);
    assert(nonzero_frames >= 1);
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    step(0, 0);
    step(0, 0);
    printf("retail adapter sound: nonzero_frames=%u\n", nonzero_frames);
}

/* The adapter admits authored content at version 3 and refuses version 2 with
 * the same path-free message as every other refusal. */
static void check_version_refusal(void)
{
    uint8_t *fixture = phase2_fixture_make(0);
    assert(fixture);
    fixture[4] = 2;
    struct retro_game_info game = {.data = fixture, .size = PHASE2_BYTES};
    unsigned before = errors;
    error_log[0] = '\0';
    assert(!retro_load_game(&game));
    assert(strcmp(error_log, "QuarterMuncher refused content\n") == 0);
    assert(strchr(error_log, '/') == NULL);
    errors = before; /* The refusal is expected; it is not a guest stop. */
    free(fixture);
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

/* With QM_PROBE the adapter emits one path-free fault-classified record at
 * unload; without it, none appears. */
static void check_probe(void)
{
    assert(set_probe_env("1") == 0);
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, true);
    probe_lines = 0;
    have_probe = false;
    probe_log[0] = '\0';
    step(0, 0);
    assert(blank);
    retro_unload_game();
    assert(probe_lines == 1 && have_probe);
    assert(strncmp(probe_log, "probe cpu=main stop=fault", 25) == 0);
    assert(strstr(probe_log, " fault=opcode") != NULL);
    assert(strstr(probe_log, " frames=0 ") != NULL); /* The faulting call completed no frame. */
    assert(strstr(probe_log, " tdeficit=") != NULL);
    assert(strstr(probe_log, " coverage=") != NULL);
    assert(strstr(probe_log, " sdigest=") != NULL);
    /* The probe carries the YM timer/status fields and the write-order fold. */
    assert(strstr(probe_log, " ym_writes=") != NULL);
    assert(strstr(probe_log, " ym_order=") != NULL);
    assert(strstr(probe_log, " ym_a=") != NULL);
    assert(strstr(probe_log, " ym_b=") != NULL);
    assert(strstr(probe_log, " ym_c14a=") != NULL);
    assert(strstr(probe_log, " ym_c14b=") != NULL);
    assert(strstr(probe_log, " ym_status=") != NULL);
    assert(strstr(probe_log, " ym_a_frame=") != NULL);
    assert(strstr(probe_log, " ym_b_frame=") != NULL);
    /* The probe also carries the seven OKI fields and both clip counters. */
    assert(strstr(probe_log, " oki_writes=") != NULL);
    assert(strstr(probe_log, " oki_order=") != NULL);
    assert(strstr(probe_log, " oki_status=") != NULL);
    assert(strstr(probe_log, " oki_status_reads=") != NULL);
    assert(strstr(probe_log, " oki_invalids=") != NULL);
    assert(strstr(probe_log, " oki_last_invalid=") != NULL);
    assert(strstr(probe_log, " oki_first_cmd_frame=") != NULL);
    assert(strstr(probe_log, " clip_samples=") != NULL);
    assert(strstr(probe_log, " clip_run_max=") != NULL);
    assert(strchr(probe_log, '/') == NULL);

    /* A stopped guest holds one frame-boundary PC, so the full 60-frame window
     * first saw it before the window opened: waiting, with no new PCs. */
    load_shape(SHAPE_STOP);
    probe_lines = 0;
    have_probe = false;
    probe_log[0] = '\0';
    for (unsigned i = 0; i < 64; ++i)
        step(0, 0);
    retro_unload_game();
    assert(probe_lines == 1 && have_probe);
    assert(strncmp(probe_log, "probe cpu=main stop=waiting", 27) == 0);
    assert(strstr(probe_log, " frames=64 ") != NULL);
    assert(strstr(probe_log, " pcs=1 new_pcs=0") != NULL);
    assert(strstr(probe_log, " progress=0") != NULL);

    /* A spin moves the frame-boundary PC, so a short window holds PCs first
     * seen inside it: running, with new PCs. */
    load_shape(SHAPE_SPIN);
    probe_lines = 0;
    have_probe = false;
    probe_log[0] = '\0';
    for (unsigned i = 0; i < 8; ++i)
        step(0, 0);
    retro_unload_game();
    assert(probe_lines == 1 && have_probe);
    assert(strncmp(probe_log, "probe cpu=main stop=running", 27) == 0);
    assert(strstr(probe_log, " frames=8 ") != NULL);
    assert(strstr(probe_log, " new_pcs=0") == NULL);

    /* A loop whose frame-boundary PC never moves is still running. The PC ring
     * alone reports pcs=1 new_pcs=0; the instruction delta is the witness. */
    load_shape(SHAPE_LOOP);
    probe_lines = 0;
    have_probe = false;
    probe_log[0] = '\0';
    for (unsigned i = 0; i < 64; ++i)
        step(0, 0);
    retro_unload_game();
    assert(probe_lines == 1 && have_probe);
    assert(strncmp(probe_log, "probe cpu=main stop=running", 27) == 0);
    assert(strstr(probe_log, " frames=64 ") != NULL);
    assert(strstr(probe_log, " pcs=1 new_pcs=0") != NULL);
    assert(strstr(probe_log, " progress=0") == NULL);

    assert(set_probe_env("") == 0);
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, false);
    probe_lines = 0;
    have_probe = false;
    probe_log[0] = '\0';
    step(0, 0);
    retro_unload_game();
    assert(probe_lines == 0 && !have_probe);
}

int main(void)
{
    retro_set_environment(frontend);
    retro_set_video_refresh(on_video);
    retro_set_audio_sample_batch(on_audio);
    retro_set_input_poll(on_poll);
    retro_set_input_state(on_input);
    retro_init();

    check_descriptors();
    check_controls(PLAYERS_WORD, player_controls,
                   sizeof(player_controls) / sizeof(player_controls[0]));
    check_controls(SYSTEM_WORD, system_controls,
                   sizeof(system_controls) / sizeof(system_controls[0]));

    const unsigned coin = 1u << RETRO_DEVICE_ID_JOYPAD_SELECT;
    const unsigned start = 1u << RETRO_DEVICE_ID_JOYPAD_START;

    load(SYSTEM_WORD, 0x0000, false); /* Both coins locked. */
    step(0, coin);
    assert(pixel == 0xffffff);
    step(1, coin);
    assert(pixel == 0xffffff);
    step(0, start);
    assert(pixel == colour(0xefff));

    load(SYSTEM_WORD, 0x0400, false); /* Coin 1 open, coin 2 locked. */
    step(0, coin);
    assert(pixel == colour(0xfeff));
    step(1, coin);
    assert(pixel == 0xffffff);

    check_silence();
    check_silence_after_diagnostic();
    check_sound();
    check_version_refusal();

    /* The silence continues, without a gap in the total, after a guest stop and
     * through a reset back into it. */
    assert(errors == 0);
    load(PLAYERS_WORD, NO_LOCKOUT_WRITE, true);
    step(0, 0);
    assert(blank && errors == 1);
    assert(strstr(error_log, "QuarterMuncher guest stopped at cycle ") == error_log);
    assert(strchr(error_log, '/') == NULL);
    for (unsigned i = 0; i < 400; ++i)
        step(0, 0);
    assert(blank && errors == 1);
    reset();
    for (unsigned i = 0; i < 8; ++i)
        step(0, 0);
    assert(blank && errors == 2);

    check_probe();

    retro_deinit();
    puts("authored retail controls, coin lockout, video, silence and guest stop passed");
    return EXIT_SUCCESS;
}
