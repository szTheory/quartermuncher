/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"
#include "qm_machine.h"

#include <string.h>

enum { BUFFERED_PCM_FRAMES = 806 };

static retro_environment_t environment;
static retro_video_refresh_t video;
static retro_audio_sample_t audio;
static retro_audio_sample_batch_t audio_batch;
static retro_input_poll_t input_poll;
static retro_input_state_t input_state;
static retro_log_printf_t logger;
static qm_machine *machine;
static uint32_t blank_frame[QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT];
static unsigned controller[2] = {RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD};
static bool first_frame;
static bool stopped;

void retro_set_environment(retro_environment_t callback)
{
    environment = callback;
}

void retro_set_video_refresh(retro_video_refresh_t callback) { video = callback; }
void retro_set_audio_sample(retro_audio_sample_t callback) { audio = callback; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { audio_batch = callback; }
void retro_set_input_poll(retro_input_poll_t callback) { input_poll = callback; }
void retro_set_input_state(retro_input_state_t callback) { input_state = callback; }

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port < 2)
        controller[port] = device & RETRO_DEVICE_MASK;
}

void retro_init(void)
{
    struct retro_log_callback log_callback = {0};
    logger = NULL;
    if (environment && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_callback))
        logger = log_callback.log;
}

void retro_unload_game(void)
{
    qm_machine_destroy(machine);
    machine = NULL;
    first_frame = false;
    stopped = false;
}

void retro_deinit(void)
{
    retro_unload_game();
    logger = NULL;
    controller[0] = RETRO_DEVICE_JOYPAD;
    controller[1] = RETRO_DEVICE_JOYPAD;
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }

void retro_get_system_info(struct retro_system_info *info)
{
    *info = (struct retro_system_info){
        .library_name = "QuarterMuncher",
        .library_version = "0.1.0-preview.1",
        .valid_extensions = "qmd",
        .need_fullpath = false,
        .block_extract = true
    };
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
    *info = (struct retro_system_av_info){
        .geometry = {QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT,
                     4.0f / 3.0f},
        .timing = {10000000.0 / 167680.0, QM_AUDIO_RATE}
    };
}

static void install_input_descriptors(void)
{
    static const struct retro_input_descriptor controls[] = {
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin 1"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start 1"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Button 1"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Button 2"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Button 3"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin 2"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start 2"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Button 1"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Button 2"},
        {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Button 3"},
        {0, 0, 0, 0, NULL}
    };
    environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)controls);
}

bool retro_load_game(const struct retro_game_info *game)
{
    if (!game || !game->data || game->size < 5 ||
        ((const uint8_t *)game->data)[4] != 2) {
        if (logger)
            logger(RETRO_LOG_ERROR, "QuarterMuncher refused diagnostic content\n");
        return false;
    }
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment || !environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        if (logger)
            logger(RETRO_LOG_ERROR, "QuarterMuncher needs XRGB8888 video\n");
        return false;
    }
    qm_machine *candidate = qm_machine_create();
    if (!candidate || qm_machine_load(candidate, game->data, game->size) != QM_LOAD_OK ||
        !qm_machine_reset(candidate)) {
        qm_machine_destroy(candidate);
        if (logger)
            logger(RETRO_LOG_ERROR, "QuarterMuncher refused diagnostic content\n");
        return false;
    }
    retro_unload_game();
    machine = candidate;
    install_input_descriptors();
    return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *games, size_t count)
{
    (void)type;
    (void)games;
    (void)count;
    return false;
}

void retro_reset(void)
{
    if (machine) {
        stopped = !qm_machine_reset(machine);
        first_frame = false;
    }
}

static uint32_t sample_input(void)
{
    static const unsigned binds[] = {
        RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_LEFT,
        RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_UP,
        RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_Y
    };
    if (input_poll)
        input_poll();
    if (!input_state)
        return 0;

    uint32_t buttons = 0;
    for (unsigned port = 0; port < 2; ++port) {
        if (controller[port] != RETRO_DEVICE_JOYPAD)
            continue;
        for (unsigned i = 0; i < sizeof(binds) / sizeof(binds[0]); ++i) {
            if (input_state(port, RETRO_DEVICE_JOYPAD, 0, binds[i]))
                buttons |= UINT32_C(1) << (8 * port + i);
        }
        if (input_state(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT))
            buttons |= UINT32_C(1) << (16 + 2 * port);
        if (input_state(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START))
            buttons |= UINT32_C(1) << (17 + 2 * port);
    }
    return buttons;
}

static void send_audio(const qm_frame *frame)
{
    if (audio_batch) {
        int16_t stereo[2 * BUFFERED_PCM_FRAMES];
        size_t count = frame->pcm_count;
        if (count > BUFFERED_PCM_FRAMES)
            return;
        for (size_t i = 0; i < count; ++i) {
            stereo[2 * i] = frame->pcm[i];
            stereo[2 * i + 1] = frame->pcm[i];
        }
        audio_batch(stereo, count);
    } else if (audio) {
        for (size_t i = 0; i < frame->pcm_count; ++i)
            audio(frame->pcm[i], frame->pcm[i]);
    }
}

void retro_run(void)
{
    qm_frame frame;
    size_t pitch = QM_VIDEO_WIDTH * sizeof(uint32_t);
    uint32_t buttons = machine ? sample_input() : 0;
    if (!machine || stopped || !qm_machine_run_frame(machine, buttons, &frame)) {
        if (logger && machine && !stopped) {
            qm_run_result result = qm_machine_run_until(machine, 0);
            logger(RETRO_LOG_ERROR, "QuarterMuncher guest stopped at cycle %llu (code %u, PC %06x, address %06x)\n",
                   (unsigned long long)result.cycles, (unsigned)result.fault.kind,
                   (unsigned)result.fault.pc, (unsigned)result.fault.address);
        }
        stopped = true;
        if (video)
            video(blank_frame, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, pitch);
        return;
    }
    if (video)
        video(frame.pixels, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, pitch);
    send_audio(&frame);
    if (logger && !first_frame)
        logger(RETRO_LOG_INFO, "QuarterMuncher completed guest frame at cycle %llu\n",
               (unsigned long long)frame.cycles);
    first_frame = true;
}

unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
size_t retro_serialize_size(void) { return 0; }
bool retro_serialize(void *data, size_t size) { (void)data; (void)size; return false; }
bool retro_unserialize(const void *data, size_t size) { (void)data; (void)size; return false; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
    (void)index;
    (void)enabled;
    (void)code;
}
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
