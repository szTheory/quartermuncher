/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"
#include "qm_ffight.h"
#include "qm_internal.h"
#include "qm_machine.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    BUFFERED_PCM_FRAMES = 806,
    FRAME_CYCLES = 167680,
    PROGRESS_CYCLE = 285056000, /* Frame 1700. */
    PALETTE_RETURN_CYCLE = 1232310,
    PALETTE_RETURN_PC = 0x05e878
};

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
static bool retail;
static bool progress_logged;
static uint64_t retail_cycles;

/* Probe-only instrumentation for the declared 60-second route. None of this
 * reaches the guest, a frame, or any run result: it is read back only to emit
 * one log line when QM_PROBE names a run. */
enum {
    PROBE_WINDOW = 60,
    PROBE_SEEN_SLOTS = 4096 /* Above the 3,600-frame declared maximum. */
};
static bool probe_enabled;
static unsigned long probe_frames;
static uint32_t probe_ring[PROBE_WINDOW];
static uint8_t probe_progress[PROBE_WINDOW];
static uint64_t probe_last_instructions;
static unsigned probe_ring_count;
static struct {
    uint32_t pc;
    uint64_t frame;
} probe_seen[PROBE_SEEN_SLOTS];
static unsigned probe_seen_count;
static bool probe_seen_overflow;

static void reset_probe(void)
{
    probe_frames = 0;
    probe_ring_count = 0;
    probe_last_instructions = 0;
    probe_seen_count = 0;
    probe_seen_overflow = false;
    memset(probe_ring, 0, sizeof(probe_ring));
    memset(probe_progress, 0, sizeof(probe_progress));
    memset(probe_seen, 0, sizeof(probe_seen));
}

/* Record the frame boundary the just-completed frame ended on, plus whether the
 * main CPU completed any instruction during the frame. A guest that returns to
 * the same boundary PC every frame (a vblank-synchronized poll or a loop aligned
 * to the frame period) is still running, so the non-periodic instruction delta
 * is the progress witness the PC ring cannot be. */
static void record_probe_frame(void)
{
    if (!probe_enabled)
        return;
    ++probe_frames;
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    size_t slot = (size_t)(probe_frames % PROBE_WINDOW);
    probe_ring[slot] = cpu.pc;
    probe_progress[slot] = cpu.instructions > probe_last_instructions ? 1u : 0u;
    probe_last_instructions = cpu.instructions;
    if (probe_ring_count < PROBE_WINDOW)
        ++probe_ring_count;
    for (unsigned i = 0; i < probe_seen_count; ++i) {
        if (probe_seen[i].pc == cpu.pc)
            return;
    }
    if (probe_seen_count < PROBE_SEEN_SLOTS) {
        probe_seen[probe_seen_count].pc = cpu.pc;
        probe_seen[probe_seen_count].frame = probe_frames;
        ++probe_seen_count;
    } else {
        /* A declared run cannot saturate this table; if it ever does, the
         * classification fails safe to running. */
        probe_seen_overflow = true;
    }
}

static uint64_t probe_first_seen(uint32_t pc, uint64_t fallback)
{
    for (unsigned i = 0; i < probe_seen_count; ++i) {
        if (probe_seen[i].pc == pc)
            return probe_seen[i].frame;
    }
    return fallback;
}

static const char *fault_name(qm_fault_kind kind)
{
    switch (kind) {
    case QM_FAULT_ALIGNMENT: return "alignment";
    case QM_FAULT_BUS: return "bus";
    case QM_FAULT_VECTOR: return "vector";
    case QM_FAULT_FRAME: return "frame";
    case QM_FAULT_OPCODE: return "opcode";
    case QM_FAULT_CPU_STATE: return "cpu-state";
    /* The replacement sound bus counts decode holes and never faults, so no
     * producer of QM_FAULT_SOUND exists; a future one must be re-wired here. */
    case QM_FAULT_SOUND:
    case QM_FAULT_NONE: break;
    }
    return "none";
}

/* One path-free key=value line for the declared record. */
static void emit_probe(void)
{
    if (!probe_enabled || !machine)
        return;
    qm_run_result run = qm_machine_run_until(machine, 0);
    qm_probe_state probe = qm_machine_probe_state(machine);
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    qm_sound_bus_state bus = qm_machine_sound_bus_state(machine);
    uint64_t sdigest = qm_sound_bus_digest(sound);
    bool faulted = run.state == QM_RUN_FAULT;
    const char *fault = faulted ? fault_name(run.fault.kind) : "none";
    /* Only the main CPU can fault in this phase; the sound bus counts decode
     * holes instead of producing QM_FAULT_SOUND. */
    const char *cpu_name = "main";
    uint32_t pc = faulted ? run.fault.pc : cpu.pc;

    unsigned window = probe_frames < PROBE_WINDOW ? (unsigned)probe_frames
                                                  : (unsigned)PROBE_WINDOW;
    uint64_t window_start = window ? probe_frames - (unsigned long)window + 1 : 0;
    uint32_t distinct[PROBE_WINDOW];
    unsigned pcs = 0;
    unsigned new_pcs = 0;
    unsigned progressed = 0;
    for (unsigned i = 0; i < window; ++i) {
        uint64_t frame = probe_frames - (unsigned long)window + 1 + i;
        size_t slot = (size_t)(frame % PROBE_WINDOW);
        uint32_t window_pc = probe_ring[slot];
        if (probe_progress[slot] != 0u)
            ++progressed;
        bool seen = false;
        for (unsigned j = 0; j < pcs; ++j) {
            if (distinct[j] == window_pc) {
                seen = true;
                break;
            }
        }
        if (!seen)
            distinct[pcs++] = window_pc;
    }
    for (unsigned j = 0; j < pcs; ++j) {
        if (probe_first_seen(distinct[j], window_start) >= window_start)
            ++new_pcs;
    }

    const char *stop;
    if (faulted)
        stop = "fault";
    else if (probe_seen_overflow || new_pcs != 0 || progressed != 0)
        stop = "running";
    else
        stop = "waiting";

    char latch[48] = "none";
    char irq[48] = "none";
    if (probe.have_latch)
        snprintf(latch, sizeof(latch), "%" PRIu64 ":%06" PRIx32 ":%u:%04x",
                 probe.latch_cycle, probe.latch_address, (unsigned)probe.latch_size,
                 (unsigned)probe.latch_value);
    if (probe.have_irq)
        snprintf(irq, sizeof(irq), "%" PRIu64 ":%u", probe.irq_cycle,
                 (unsigned)probe.irq_level);
    if (logger)
        logger(RETRO_LOG_INFO,
               "probe cpu=%s stop=%s frames=%lu cycles=%" PRIu64
               " pc=%06" PRIx32 " address=%06" PRIx32 " opcode=%04x fault=%s"
               " last_latch=%s last_irq=%s window=60 pcs=%u new_pcs=%u"
               " progress=%u"
               " mode=%u iff1=%u tdeficit=%" PRIu64 " holes_r=%" PRIu32
               " holes_w=%" PRIu32 " coverage=%" PRIu32 ":%" PRIu32
               " sdigest=%016" PRIx64
               " ym_writes=%" PRIu32 " ym_order=%016" PRIx64
               " ym_a=%" PRIu32 " ym_b=%" PRIu32 " ym_c14a=%" PRIu32
               " ym_c14b=%" PRIu32 " ym_status=%u ym_a_frame=%" PRIu32
               " ym_b_frame=%" PRIu32
               " oki_writes=%" PRIu32 " oki_order=%016" PRIx64
               " oki_status=%u oki_status_reads=%" PRIu32 " oki_invalids=%" PRIu32
               " oki_last_invalid=%u oki_first_cmd_frame=%" PRIu32
               " clip_samples=%" PRIu32 " clip_run_max=%" PRIu32 "\n",
               cpu_name, stop, probe_frames, run.cycles, pc, run.fault.address,
               (unsigned)run.fault.opcode, fault, latch, irq, pcs, new_pcs,
               progressed,
               (unsigned)bus.interrupt_mode, (unsigned)bus.iff1, bus.deficit_max,
               bus.holes_read, bus.holes_write, bus.coverage_base_count,
               bus.coverage_prefixed_count, sdigest,
               bus.ym_writes, bus.ym_order, bus.ym_timer_a, bus.ym_timer_b,
               bus.ym_clear_a, bus.ym_clear_b, (unsigned)bus.ym_status,
               bus.ym_a_frame, bus.ym_b_frame, bus.oki_writes, bus.oki_order,
               (unsigned)bus.oki_status, bus.oki_status_reads, bus.oki_invalids,
               (unsigned)bus.oki_last_invalid, bus.oki_first_cmd_frame,
               bus.clip_samples, bus.clip_run_max);
}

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
    emit_probe();
    qm_machine_destroy(machine);
    machine = NULL;
    first_frame = false;
    stopped = false;
    retail = false;
    progress_logged = false;
    retail_cycles = 0;
    probe_enabled = false;
    reset_probe();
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
        .library_version = "0.1.0-preview.3", /* x-release-please-version */
        .valid_extensions = "qmd|qmff",
        .need_fullpath = false,
        .block_extract = true
    };
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
    *info = (struct retro_system_av_info){
        .geometry = {QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT,
                     4.0f / 3.0f},
        .timing = {10000000.0 / (double)FRAME_CYCLES, QM_AUDIO_RATE}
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
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Button 1"}, /* mutate: descriptor */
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
    bool ffight = game && game->data && game->size >= 4 &&
                  memcmp(game->data, qm_ffight_bundle_header, 4) == 0;
    bool diagnostic = game && game->data && game->size >= 5 &&
                      ((const uint8_t *)game->data)[4] == 3;
    qm_machine *candidate = ffight || diagnostic ? qm_machine_create() : NULL;
    bool loaded = candidate && (ffight
        ? qm_machine_load_ffight_bundle(candidate, game->data, game->size) == QM_FFIGHT_OK
        : qm_machine_load(candidate, game->data, game->size) == QM_LOAD_OK);
    if (!loaded || !qm_machine_reset(candidate)) {
        qm_machine_destroy(candidate);
        if (logger)
            logger(RETRO_LOG_ERROR, "QuarterMuncher refused content\n");
        return false;
    }
    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment || !environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        qm_machine_destroy(candidate);
        if (logger)
            logger(RETRO_LOG_ERROR, "QuarterMuncher needs XRGB8888 video\n");
        return false;
    }
    retro_unload_game();
    const char *probe = getenv("QM_PROBE");
    probe_enabled = probe && probe[0] != '\0' && strcmp(probe, "0") != 0;
    machine = candidate;
    retail = ffight;
    install_input_descriptors();
    if (logger && retail)
        logger(RETRO_LOG_INFO, "QuarterMuncher admitted Final Fight (World, set 1) for startup diagnostics\n");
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
        progress_logged = false;
        retail_cycles = 0;
        reset_probe();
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
        if (input_state(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT)) buttons |= UINT32_C(1) << (16 + 2 * port); /* mutate: adapter-coin */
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

static void log_guest_stop(qm_fault fault)
{
    if (logger)
        logger(RETRO_LOG_ERROR,
               "QuarterMuncher guest stopped at cycle %" PRIu64
               " (code %u, PC %06" PRIx32 ", address %06" PRIx32 ", opcode %04x)\n",
               fault.cycle, (unsigned)fault.kind, fault.pc, fault.address, (unsigned)fault.opcode);
}

/* One frame period of the retail guest, with the one-shot progress lines. */
static bool run_retail_frame(uint32_t buttons, qm_frame *frame)
{
    if (retail_cycles < PALETTE_RETURN_CYCLE &&
        retail_cycles + FRAME_CYCLES >= PALETTE_RETURN_CYCLE) {
        qm_run_result result = qm_machine_run_until(machine, PALETTE_RETURN_CYCLE);
        if (result.state == QM_RUN_RUNNING && result.cycles == PALETTE_RETURN_CYCLE &&
            qm_machine_cpu_state(machine).pc == PALETTE_RETURN_PC && logger)
            logger(RETRO_LOG_INFO,
                   "QuarterMuncher observed retail palette RAM self-test return at cycle %" PRIu64
                   " (PC %06x)\n", result.cycles, (unsigned)PALETTE_RETURN_PC);
    }
    if (!qm_machine_run_frame(machine, buttons, frame))
        return false;
    retail_cycles = frame->cycles;
    if (retail_cycles >= PROGRESS_CYCLE && !progress_logged) {
        if (logger)
            logger(RETRO_LOG_INFO,
                   "QuarterMuncher retail guest still running at cycle %" PRIu64
                   " (PC %06" PRIx32 ")\n", retail_cycles, qm_machine_cpu_state(machine).pc);
        progress_logged = true;
    }
    return true;
}

void retro_run(void)
{
    qm_frame frame;
    size_t pitch = QM_VIDEO_WIDTH * sizeof(uint32_t);
    uint32_t buttons = machine ? sample_input() : 0;
    if (!machine || stopped || !(retail ? run_retail_frame(buttons, &frame)
                                        : qm_machine_run_frame(machine, buttons, &frame))) {
        if (machine && !stopped)
            log_guest_stop(qm_machine_run_until(machine, 0).fault);
        stopped = true;
        if (video)
            video(blank_frame, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, pitch);
        /* One machine-owned helper carries the stopped cadence, so the whole
         * total stays exactly frames * 167680 * 48000 / 10000000. */
        if (retail && machine) {
            qm_frame quiet;
            if (qm_machine_silence_frame(machine, &quiet))
                send_audio(&quiet);
        }
        return;
    }
    if (video) video(frame.pixels, QM_VIDEO_WIDTH, QM_VIDEO_HEIGHT, pitch); /* mutate: frame-video */
    send_audio(&frame); /* mutate: retail-audio */
    if (!retail && logger && !first_frame)
        logger(RETRO_LOG_INFO, "QuarterMuncher completed guest frame at cycle %llu\n",
               (unsigned long long)frame.cycles);
    first_frame = true;
    record_probe_frame();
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
