/* SPDX-License-Identifier: Apache-2.0 */
/* A stand-in core for the witness's controls. The content is "QMFF" and then
 * the name of one behaviour: "silent" and "loud" both meet the retail audio
 * rule, because a complete, paced batch is accepted whether silent or loud;
 * "stop" also meets it and reports a guest stop during its fourth call,
 * "resize" also meets it and sends one frame of the wrong size during its
 * fourth call, and each other name breaks exactly one part of the rule
 * ("short" and "long" send an 803 or 806 frame batch). "probe-waiting",
 * "probe-running", "probe-fault", "probe-short", "probe-deficit" and
 * "probe-lying" instead emit one probe line during their fourth call;
 * "probe-running" is non-silent, so it meets the retail acceptance mode's PCM
 * requirement, while "probe-silent" emits the same valid running record over a
 * paced all-zero batch and is the silence negative; "probe-short" reports fewer
 * completed frames than calls for its declared fault (which the witness must
 * accept), "probe-deficit" declares a T-state deficit at the bound so the
 * witness must refuse it, and "probe-lying"'s waiting class contradicts its
 * counts so the witness must refuse it. "probe-noym", "probe-malformed",
 * "probe-order" and "probe-frame" each break one YM field the witness must
 * require and bound; "probe-nooki", "probe-oki-malformed", "probe-oki-order",
 * "probe-oki-frame" and "probe-clip" break one OKI or clip field in the same
 * way. */
#include "libretro.h"

#include <stdint.h>
#include <string.h>

enum { WIDTH = 384, HEIGHT = 224, MOST = 810 };

static retro_video_refresh_t video;
static retro_audio_sample_t sample;
static retro_audio_sample_batch_t batch;
static uint32_t pixels[WIDTH * HEIGHT];
static int16_t pcm[2 * MOST];
static char mode[32];
static uint64_t calls;
static unsigned long deficit;
static retro_log_printf_t logger;

/* Frames of silence due after this many calls. */
static uint64_t due(uint64_t count)
{
    return count * 167680 * 48000 / 10000000;
}

void retro_set_environment(retro_environment_t callback)
{
    struct retro_log_callback log = {0};
    logger = callback(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) ? log.log : 0;
}
void retro_set_video_refresh(retro_video_refresh_t callback) { video = callback; }
void retro_set_audio_sample(retro_audio_sample_t callback) { sample = callback; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { batch = callback; }
void retro_set_input_poll(retro_input_poll_t callback) { (void)callback; }
void retro_set_input_state(retro_input_state_t callback) { (void)callback; }
void retro_init(void) {}
void retro_deinit(void) {}
void retro_unload_game(void) {}

bool retro_load_game(const struct retro_game_info *game)
{
    if (!game || !game->data || game->size < 4 || game->size - 4 >= sizeof(mode))
        return false;
    memset(mode, 0, sizeof(mode));
    memcpy(mode, (const char *)game->data + 4, game->size - 4);
    pixels[0] = UINT32_C(0xffffff); /* A reference needs a second colour. */
    calls = 0;
    deficit = 0;
    return true;
}

void retro_run(void)
{
    ++calls;
    if (calls == 4 && logger && strcmp(mode, "stop") == 0)
        logger(RETRO_LOG_ERROR, "stand-in guest stopped\n");
    if (calls == 4 && logger) {
        /* One declared probe record per mode, with every required field. */
        const char *stop = NULL;
        const char *fault = "fault=none";
        const char *counts = NULL;
        const char *frame_field = "frames=4";
        const char *ym = " ym_writes=0 ym_order=0000000000000000 ym_a=0 ym_b=0"
                         " ym_c14a=0 ym_c14b=0 ym_status=0 ym_a_frame=0"
                         " ym_b_frame=0 progress=0";
        const char *oki = " oki_writes=0 oki_order=0000000000000000 oki_status=240"
                          " oki_status_reads=0 oki_invalids=0 oki_last_invalid=0"
                          " oki_first_cmd_frame=0 clip_samples=0 clip_run_max=0";
        if (strcmp(mode, "probe-waiting") == 0) {
            stop = "stop=waiting";
            counts = "pcs=2 new_pcs=0";
        } else if (strcmp(mode, "probe-running") == 0) {
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
        } else if (strcmp(mode, "probe-silent") == 0) {
            /* The same valid running record over a paced all-zero batch: the
             * retail acceptance mode must reach the silence refusal. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
        } else if (strcmp(mode, "probe-fault") == 0) {
            stop = "stop=fault";
            fault = "fault=opcode";
            counts = "pcs=4 new_pcs=1";
        } else if (strcmp(mode, "probe-short") == 0) {
            /* A fault stops the frame, so the core reports fewer completed
             * frames than the calls made; the witness must accept that. */
            stop = "stop=fault";
            fault = "fault=opcode";
            counts = "pcs=3 new_pcs=1";
            frame_field = "frames=3";
        } else if (strcmp(mode, "probe-deficit") == 0) {
            /* A deficit at the bound must be refused, not accepted. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            deficit = 24;
        } else if (strcmp(mode, "probe-lying") == 0) {
            stop = "stop=waiting";
            counts = "pcs=8 new_pcs=3";
        } else if (strcmp(mode, "probe-noym") == 0) {
            /* A record without the write-order fold must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            ym = " ym_writes=0 ym_a=0 ym_b=0 ym_c14a=0 ym_c14b=0"
                 " ym_status=0 ym_a_frame=0 ym_b_frame=0 progress=0";
        } else if (strcmp(mode, "probe-malformed") == 0) {
            /* A non-numeric status count must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            ym = " ym_writes=0 ym_order=0000000000000000 ym_a=0 ym_b=0"
                 " ym_c14a=0 ym_c14b=0 ym_status=abc ym_a_frame=0"
                 " ym_b_frame=0 progress=0";
        } else if (strcmp(mode, "probe-order") == 0) {
            /* A 15-digit fold is not the declared 16-digit shape. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            ym = " ym_writes=0 ym_order=0123456789abcde ym_a=0 ym_b=0"
                 " ym_c14a=0 ym_c14b=0 ym_status=0 ym_a_frame=0"
                 " ym_b_frame=0 progress=0";
        } else if (strcmp(mode, "probe-frame") == 0) {
            /* A first-read frame after the run must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            ym = " ym_writes=0 ym_order=0000000000000000 ym_a=0 ym_b=0"
                 " ym_c14a=0 ym_c14b=0 ym_status=0 ym_a_frame=99"
                 " ym_b_frame=0 progress=0";
        } else if (strcmp(mode, "probe-nooki") == 0) {
            /* A record without oki_writes must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            oki = " oki_order=0000000000000000 oki_status=240"
                  " oki_status_reads=0 oki_invalids=0 oki_last_invalid=0"
                  " oki_first_cmd_frame=0 clip_samples=0 clip_run_max=0";
        } else if (strcmp(mode, "probe-oki-malformed") == 0) {
            /* A non-numeric status-read count must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            oki = " oki_writes=0 oki_order=0000000000000000 oki_status=240"
                  " oki_status_reads=abc oki_invalids=0 oki_last_invalid=0"
                  " oki_first_cmd_frame=0 clip_samples=0 clip_run_max=0";
        } else if (strcmp(mode, "probe-oki-order") == 0) {
            /* A 15-digit OKI fold is not the declared 16-digit shape. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            oki = " oki_writes=0 oki_order=0123456789abcde oki_status=240"
                  " oki_status_reads=0 oki_invalids=0 oki_last_invalid=0"
                  " oki_first_cmd_frame=0 clip_samples=0 clip_run_max=0";
        } else if (strcmp(mode, "probe-oki-frame") == 0) {
            /* A first-command frame after the run must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            oki = " oki_writes=0 oki_order=0000000000000000 oki_status=240"
                  " oki_status_reads=0 oki_invalids=0 oki_last_invalid=0"
                  " oki_first_cmd_frame=99 clip_samples=0 clip_run_max=0";
        } else if (strcmp(mode, "probe-clip") == 0) {
            /* A clip run above the structural bound must be refused. */
            stop = "stop=running";
            counts = "pcs=70 new_pcs=3";
            oki = " oki_writes=0 oki_order=0000000000000000 oki_status=240"
                  " oki_status_reads=0 oki_invalids=0 oki_last_invalid=0"
                  " oki_first_cmd_frame=0 clip_samples=9 clip_run_max=5";
        }
        if (stop)
            logger(RETRO_LOG_INFO,
                   "probe cpu=main %s %s cycles=670720 pc=000100"
                   " address=000000 opcode=4e71 %s last_latch=none last_irq=none"
                   " window=60 %s mode=1 iff1=1 tdeficit=%lu holes_r=0 holes_w=0"
                   " coverage=1:0 sdigest=0000000000000000%s%s\n",
                   stop, frame_field, fault, counts, deficit, ym, oki);
    }
    size_t frames = (size_t)(due(calls) - due(calls - 1));
    unsigned width = calls == 4 && strcmp(mode, "resize") == 0 ? WIDTH / 2 : WIDTH;
    video(pixels, width, HEIGHT, WIDTH * sizeof(uint32_t));
    pcm[0] = strcmp(mode, "loud") == 0 || strcmp(mode, "probe-running") == 0;
    if (strcmp(mode, "drift") == 0) {
        batch(pcm, 804); /* A legal length whose sum falls behind. */
    } else if (strcmp(mode, "uneven") == 0) {
        /* Illegal lengths with the right sum after an even number of calls. */
        batch(pcm, calls % 2 ? frames - 2 : frames + 2);
    } else if (strcmp(mode, "short") == 0) {
        /* A legal total is not enough: 803 frames is off by one low. */
        batch(pcm, frames - 1);
    } else if (strcmp(mode, "long") == 0) {
        /* A legal total is not enough: 806 frames is off by one high. */
        batch(pcm, frames + 1);
    } else if (strcmp(mode, "bunched") == 0) {
        /* The right batches, none on odd calls and two on even ones. */
        if (calls % 2 == 0) {
            batch(pcm, (size_t)(due(calls - 1) - due(calls - 2)));
            batch(pcm, frames);
        }
    } else {
        batch(pcm, frames);
    }
    if (strcmp(mode, "sample") == 0)
        sample(0, 0);
}
