/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"

#include <assert.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned videos;
static unsigned audio_calls;
static unsigned polls;
static unsigned pad;
static bool nonzero_pcm;
static uint32_t high;
static uint32_t low;
static uint32_t marker_destination;
static char error_log[256];
static unsigned errors;

static void on_log(enum retro_log_level level, const char *format, ...)
{
    if (level == RETRO_LOG_ERROR) {
        ++errors;
        va_list args;
        va_start(args, format);
        vsnprintf(error_log, sizeof(error_log), format, args);
        va_end(args);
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
    assert(data && width == 384 && height == 224 && pitch == width * sizeof(uint32_t));
    const uint32_t *row = (const uint32_t *)((const uint8_t *)data + 96 * pitch);
    high = row[176];
    low = row[178];
    marker_destination = row[200];
    ++videos;
}

static size_t on_audio(const int16_t *samples, size_t frames)
{
    assert(frames >= 804 && frames <= 805);
    for (size_t i = 0; i < frames; ++i) {
        assert(samples[i * 2] == samples[i * 2 + 1]);
        if (samples[i * 2] != 0)
            nonzero_pcm = true;
    }
    ++audio_calls;
    return frames;
}

static void on_poll(void) { ++polls; }

static int16_t on_input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    assert(port < 2 && device == RETRO_DEVICE_JOYPAD && index == 0 && id < 16);
    return port == 0 && (pad & (1u << id)) != 0u;
}

struct abi {
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*get_system_info)(struct retro_system_info *);
    void (*get_system_av_info)(struct retro_system_av_info *);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void (*init)(void);
    void (*deinit)(void);
    void (*run)(void);
    void (*reset)(void);
    unsigned (*api_version)(void);
};

static void step(const struct abi *api, unsigned buttons)
{
    unsigned total = videos + 1;
    pad = buttons;
    nonzero_pcm = false;
    api->run();
    assert(videos == total && audio_calls == total && polls == total);
}

static uint8_t *read_fixture(const char *path, size_t *size)
{
    FILE *stream = fopen(path, "rb");
    assert(stream && fseek(stream, 0, SEEK_END) == 0);
    long length = ftell(stream);
    assert(length > 0 && length < 2000000 && fseek(stream, 0, SEEK_SET) == 0);
    *size = (size_t)length;
    uint8_t *bytes = malloc(*size);
    assert(bytes && fread(bytes, 1, *size, stream) == *size && fclose(stream) == 0);
    return bytes;
}

int main(int argc, char **argv)
{
    assert(argc == 4); /* CORE CONTENT EXPECTED_VERSION */
    void *module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        fprintf(stderr, "%s\n", dlerror());
        return EXIT_FAILURE;
    }
    struct abi api;
    /* POSIX supplies an address convertible to a function pointer via dlsym. */
#define LINK(member) do { \
        void *symbol = dlsym(module, "retro_" #member); \
        assert(symbol && sizeof(symbol) == sizeof(api.member)); \
        memcpy(&api.member, &symbol, sizeof(api.member)); \
    } while (0)
    LINK(set_environment);
    LINK(set_video_refresh);
    LINK(set_audio_sample_batch);
    LINK(set_input_poll);
    LINK(set_input_state);
    LINK(get_system_info);
    LINK(get_system_av_info);
    LINK(load_game);
    LINK(unload_game);
    LINK(init);
    LINK(deinit);
    LINK(run);
    LINK(reset);
    LINK(api_version);
#undef LINK

    assert(api.api_version() == RETRO_API_VERSION);
    struct retro_system_info info;
    api.get_system_info(&info);
    assert(strcmp(info.library_name, "QuarterMuncher") == 0);
    assert(strcmp(info.library_version, argv[3]) == 0);
    assert(!info.need_fullpath && strcmp(info.valid_extensions, "qmd|qmff") == 0);
    struct retro_system_av_info av;
    api.get_system_av_info(&av);
    assert(av.geometry.base_width == 384 && av.geometry.base_height == 224);
    assert(av.timing.sample_rate == 48000 && av.timing.fps > 59.63 && av.timing.fps < 59.64);

    api.set_environment(frontend);
    api.set_video_refresh(on_video);
    api.set_audio_sample_batch(on_audio);
    api.set_input_poll(on_poll);
    api.set_input_state(on_input);
    api.init();

    size_t size;
    uint8_t *bytes = read_fixture(argv[2], &size);
    struct retro_game_info game = {.path = argv[2], .data = bytes, .size = size};
    bytes[0] ^= 1;
    assert(!api.load_game(&game));
    bytes[0] ^= 1;
    assert(api.load_game(&game));
    memset(bytes, 0, size);
    free(bytes);

    step(&api, 1u << RETRO_DEVICE_ID_JOYPAD_START);
    assert(!nonzero_pcm && high == 0x0000ffu && low == 0x00ff00u);
    step(&api, 1u << RETRO_DEVICE_ID_JOYPAD_SELECT);
    assert(!nonzero_pcm);
    step(&api, 1u << RETRO_DEVICE_ID_JOYPAD_SELECT);
    assert(!nonzero_pcm);
    step(&api, 1u << RETRO_DEVICE_ID_JOYPAD_START);
    assert(nonzero_pcm);
    step(&api, 1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
    assert(high == 0x0000ffu && low == 0xff0000u);

    /* Try full-length wrong-set bytes and a truncated retail bundle after input.
     * The current authored sprite and frame/PCM callbacks must continue. */
    size_t retail_size = 0x350008;
    uint8_t *wrong_set = calloc(1, retail_size);
    assert(wrong_set);
    memcpy(wrong_set, "QMFF\1", 5);
    struct retro_game_info invalid = {.path = "/private/example.qmff", .data = wrong_set,
                                      .size = retail_size};
    assert(!api.load_game(&invalid));
    assert(strcmp(error_log, "QuarterMuncher refused content\n") == 0);
    invalid.size--;
    error_log[0] = '\0';
    assert(!api.load_game(&invalid));
    assert(strcmp(error_log, "QuarterMuncher refused content\n") == 0);
    free(wrong_set);
    /* The authored fixture is admitted at version 3; the same bytes at version
     * 2 are refused path-free, and the loaded guest continues. */
    bytes = read_fixture(argv[2], &size);
    bytes[4] = 2;
    game.data = bytes;
    game.size = size;
    error_log[0] = '\0';
    assert(!api.load_game(&game));
    assert(strcmp(error_log, "QuarterMuncher refused content\n") == 0);
    assert(strchr(error_log, '/') == NULL);
    free(bytes);
    step(&api, 0);
    assert(low == 0x00ff00u && marker_destination == 0xff0000u);
    api.reset();
    step(&api, 0);
    assert(!nonzero_pcm && low == 0x00ff00u);

    /* No audio callback arrives without a run: an unload, a reload and the
     * next unload each leave the batch count where the last completed frame
     * left it. The reload's first frame is silent and the batch count resumes
     * at one callback per run with the 804/805 sample shape. */
    unsigned before_unload = audio_calls;
    api.unload_game();
    assert(audio_calls == before_unload);
    bytes = read_fixture(argv[2], &size);
    game.data = bytes;
    game.size = size;
    assert(api.load_game(&game));
    free(bytes);
    unsigned before_reload = audio_calls;
    step(&api, 0);
    assert(!nonzero_pcm && low == 0x00ff00u);
    assert(audio_calls == before_reload + 1);
    unsigned before_reload_unload = audio_calls;
    api.unload_game();
    assert(audio_calls == before_reload_unload);

    /* The first sound program byte is the first payload after the graphics.
     * The retired control planted 0xFF as the first sound opcode and expected a
     * sound fault; the general core executes 0xFF as RST 38h, so a valid
     * infinite program is now the meaningful negative. JR -2 loops forever,
     * never keys a device, and the frame still completes with silent PCM and
     * no guest stop. */
    bytes = read_fixture(argv[2], &size);
    const size_t first_z80_opcode = 80 + 2048 + 0x110080;
    assert(size > first_z80_opcode + 1);
    bytes[first_z80_opcode] = 0x18;     /* JR */
    bytes[first_z80_opcode + 1] = 0xfe; /* -2: branch to self */
    game.data = bytes;
    game.size = size;
    error_log[0] = '\0';
    assert(api.load_game(&game));
    free(bytes);
    unsigned before_loop = videos;
    unsigned errors_before_loop = errors;
    nonzero_pcm = false;
    api.run();
    assert(videos == before_loop + 1 && polls == videos && audio_calls == before_loop + 1);
    assert(!nonzero_pcm);
    assert(errors == errors_before_loop);
    assert(strstr(error_log, "guest stopped") == NULL && strchr(error_log, '/') == NULL);
    /* The JR -2 run is the only callback since the reload, so this count is
     * recorded fresh here and must survive the final unload and deinit. */
    unsigned before_final_unload = audio_calls;
    api.unload_game();
    assert(audio_calls == before_final_unload);
    api.deinit();
    assert(audio_calls == before_final_unload);
    assert(dlclose(module) == 0);

    puts("Installed libretro probe observed coin, start, sprite motion, timed audio, reset, reload, retail refusal and no audio callback after unload");
    return EXIT_SUCCESS;
}
