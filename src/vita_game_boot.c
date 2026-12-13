#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vita_config.h"
#include "vita_boot_status.h"
#include "vita_pgo.h"
#include "vita_services.h"
#include "gc_memory.h"
#include "vita_math_context.h"
#include "vita_pgo.h"
#include "vita_controls.h"
#include "vita_touch_ui.h"
#include "vita_cheats.h"
#ifndef SMBITA_USE_GXM
#include "gx_program.h"
#else
#include "iso.h"
#include "vita_disc_preload.h"
#include "vita_render_jobs.h"
#include "vita_load_prof.h"
#include "gx_texture_cache.h"
#include "vita_dev_menu.h"
#include "vita_play_clock.h"
#endif
#include "gx_vitagl.h"

#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#ifndef SMBITA_USE_GXM
#include <vitaGL.h>
#endif
#endif

/* Decompiled Main Game entry point (main_loop/main_loop.c) and runtime init. */
extern void _prolog(void);
extern bool platform_load_iso(const char *path);
extern bool render_init(const char *backend, int width, int height, bool vsync, int msaa);
extern bool audio_init(void);
extern void input_init(void);
extern void pc_font_ext_init(int locale_id);
void __real_draw_ui(void);

#ifdef SMBITA_USE_GXM
extern char *g_curr_main_mode_name, *g_curr_sub_mode_name;
static int skip_blank_effect_capture = 1;
int smbita_skip_blank_effect_capture(void)
{
    extern int smbita_gxm_readback_unavailable(void);
    return skip_blank_effect_capture && smbita_gxm_readback_unavailable();
}

#ifdef SMBITA_PGO_GENERATE
static int story_profile_complete;
#endif
extern unsigned char g_currently_visible_menu_screen;
extern int16_t current_stage_id;
void smbita_log_wormhole_warp(void)
{
    if (!smbita_load_prof_enabled) return;
    extern long g_dbg_frame_counter;
    char row[100];
    const int n = snprintf(row, sizeof row, "WORMHOLE_WARP f=%ld stage=%d",
                           g_dbg_frame_counter, current_stage_id);
    if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
}

void __real_pc_srand(unsigned seed);
void __wrap_pc_srand(unsigned seed) {
    static int first = 1;
    if (first) {
        first = 0;
        FILE *replay = fopen("ux0:data/SMBITA/local_qa.txt","rb");
        if (replay) {
            fclose(replay);
            FILE *file = fopen("ux0:data/SMBITA/qa_seed.txt","r");
            if (file) {
                unsigned fixed;
                if (fscanf(file,"%u",&fixed)==1) seed=fixed;
                fclose(file);
            }
        }
    }
    __real_pc_srand(seed);
}
int __real_iso_file_read_at(ISOArchive *, int, unsigned int, unsigned int, void *);
bool __real_iso_extract_file(ISOArchive *, int, void **, size_t *);
void __real_decompress_lz(void *, void *);
void __real_load_disc_queue(void);
void __real_load_stage(int stage_id);
int get_stage_world_theme(int stage_id);
void __real_mode_tick(void);
void __real_polydisp_main(void);
void __real_g_draw_bg(void);
void __real_g_draw_ball_and_ape(void);
void __real_g_draw_minimap(void);
void __real_pool_tick(void);
void __real_tick_events(void);
void __real_fn_1_D27E4(int mask);
void smbita_gxm_world_end(void);
void smbita_prepare_boot_art(ISOArchive *, FILE *);
void smbita_release_boot_logos(void);
ISOArchive *platform_get_iso_archive(void);
void pc_game_set_wide_mode(int);
void smbita_gxm_background_begin(void);
void smbita_gxm_background_end(void);
void smbita_actor_job_begin(void);
void smbita_actor_job_end(void);
int smbita_gxm_background_enabled(void);
void render_end_frame(void);
int smbita_scene_actor_scope(int);

int smbita_story_selector_ape_lod(void)
{
    FILE *setting = smbita_open_setting("story_selector_ape_lod.txt");
    if (!setting) return 1;
    const int use_medium = fgetc(setting) == '1';
    fclose(setting);
    return use_medium;
}

SmbitaStoryDrawProbe smbita_story_draw_begin(void)
{
    extern long g_dbg_frame_counter;
    extern unsigned smbita_gxm_queued_vertex_bytes(void);
    if (!smbita_core0_audit || g_dbg_frame_counter % 120) return (SmbitaStoryDrawProbe){0};
    render_end_frame();
    return (SmbitaStoryDrawProbe){sceKernelGetSystemTimeWide(), smbita_gxm_queued_vertex_bytes()};
}

void smbita_story_draw_end(const char *component, SmbitaStoryDrawProbe probe)
{
    if (!probe.start) return;
    extern unsigned smbita_gxm_queued_vertex_bytes(void);
    render_end_frame();
    char line[126];
    const int n = snprintf(line, sizeof line, "STORY_UI component=%s us=%llu vertex_bytes=%u",
        component, (unsigned long long)(sceKernelGetSystemTimeWide() - probe.start),
        smbita_gxm_queued_vertex_bytes() - probe.vertex_bytes);
    if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
}

void __wrap_g_draw_ball_and_ape(void) {
    int previous=smbita_scene_actor_scope(1);
    __real_g_draw_ball_and_ape();
    render_end_frame();
    smbita_scene_actor_scope(previous);
}

void __wrap_g_draw_bg(void) {
    extern void smbita_world_stream_poll(void);
    extern void smbita_world_stream_frame(int playable);
    smbita_world_stream_frame(g_curr_sub_mode_name &&
                              (!strcmp(g_curr_sub_mode_name,"SMD_GAME_READY_MAIN") ||
                               !strcmp(g_curr_sub_mode_name,"SMD_GAME_PLAY_MAIN")));
    smbita_world_stream_poll();
    if (!smbita_gxm_background_enabled()) { __real_g_draw_bg(); return; }
    render_end_frame();
    smbita_gxm_background_begin();
    __real_g_draw_bg();
    render_end_frame();
    smbita_gxm_background_end();
}

int __wrap_iso_file_read_at(ISOArchive *archive, int index, unsigned int offset,
                            unsigned int size, void *dest) {
    uint64_t started = smbita_load_prof_start();
    if (smbita_disc_cache_copy(archive, index, offset, size, dest)) {
        if (started) smbita_load_prof_cache_hit(size);
        return 0;
    }
    if (!started) started = sceKernelGetSystemTimeWide();
    const char *asset = smbita_load_prof_enabled ? iso_entry_name(archive, index) : NULL;
    int result = smbita_game_data_read(archive,index,offset,size,dest) ? 0 :
                 __real_iso_file_read_at(archive, index, offset, size, dest);
    if (result >= 0 && !offset && size == 0x60)
        smbita_disc_stream_header(archive, index, dest);
    smbita_load_prof_read(started, asset, result < 0 ? 0 : size);
    return result;
}

bool __wrap_iso_extract_file(ISOArchive *archive, int index, void **dest, size_t *size) {
    uint64_t started = smbita_load_prof_start();
    const ISOFileEntry *entry=iso_get_file(archive,index);
    if(entry && !entry->is_directory && smbita_disc_cache_available(archive,index,entry->size)) {
        void *copy=malloc(entry->size);
        if(copy) {
            if(smbita_disc_cache_copy(archive,index,0,entry->size,copy)) {
                *dest=copy;*size=entry->size;
                if(started) smbita_load_prof_cache_hit(entry->size);
                return true;
            }
            free(copy);
        }
    }
    if (!started) started = sceKernelGetSystemTimeWide();
    const char *asset = smbita_load_prof_enabled ? iso_entry_name(archive, index) : NULL;
    if (entry && dest && size && smbita_game_data_has(archive,index)) {
        void *copy=malloc(entry->size);
        if (copy && smbita_game_data_read(archive,index,0,entry->size,copy)) {
            *dest=copy;
            *size=entry->size;
            smbita_load_prof_read(started, asset, entry->size);
            return true;
        }
        free(copy);
    }
    bool result = __real_iso_extract_file(archive, index, dest, size);
    smbita_load_prof_read(started, asset, result ? *size : 0);
    return result;
}

void __wrap_decompress_lz(void *src, void *dest) {
    uint64_t started = smbita_load_prof_start();
    __real_decompress_lz(src, dest);
    smbita_load_prof_end(LOAD_LZ, started);
}

void __wrap_load_disc_queue(void) {
    uint64_t started = smbita_load_prof_start();
    smbita_disc_preload_poll();
    __real_load_disc_queue();
    smbita_load_prof_end(LOAD_DISC_QUEUE, started);
}

static void smbita_log_stage_boundary(const char *event,int stage_id) {
    if(!smbita_load_prof_enabled)return;
    char row[96];
    int n=snprintf(row,sizeof row,"GXM stage_load event=%s stage_id=%d",event,stage_id);
    if(n>0 && (size_t)n<sizeof row)smbita_frame_log_submit(row,(size_t)n);
    smbita_frame_log_wake_writer();
}

int smbita_loaded_theme;
static int stage_warm_pending, in_mode_tick;
struct GMA;
extern struct GMA *stage_gma, *g_bg_gma;
extern unsigned smbita_avdisp_warm_archive(const struct GMA *, unsigned gpu_bytes,
                                           unsigned input_bytes);
extern void smbita_gxm_texture_batch_begin(void);
extern void smbita_gxm_texture_batch_end(void);
extern void __real_smd_game_ready_init(void);
extern void __real_smd_sel_ngc_init(void);
extern void __real_smd_author_play_init(void);
extern void __real_smd_game_scenario_init(void);

void __wrap_smd_game_ready_init(void) {
    smbita_cheats_clear_state();
    if (in_mode_tick) smbita_gxm_texture_batch_begin();
    __real_smd_game_ready_init();
}

void __wrap_smd_sel_ngc_init(void) {
    if (in_mode_tick) smbita_gxm_texture_batch_begin();
    __real_smd_sel_ngc_init();
}

void __wrap_smd_author_play_init(void) {
    if (in_mode_tick) smbita_gxm_texture_batch_begin();
    __real_smd_author_play_init();
}

void __wrap_smd_game_scenario_init(void) {
    if (in_mode_tick) smbita_gxm_texture_batch_begin();
    __real_smd_game_scenario_init();
}

void __wrap_load_stage(int stage_id) {
    smbita_cheats_clear_state();
    smbita_log_stage_boundary("begin",stage_id);
    if (in_mode_tick) smbita_gxm_texture_batch_begin();
    __real_load_stage(stage_id);
    smbita_loaded_theme = get_stage_world_theme(stage_id);
    stage_warm_pending = 1;
    smbita_log_stage_boundary("end",stage_id);
}

void __wrap_mode_tick(void) {
    smbita_disc_cache_begin();
    smbita_disc_cache_phase(g_curr_main_mode_name);
    if (g_curr_sub_mode_name && (!strcmp(g_curr_sub_mode_name, "SMD_GAME_SCENARIO_MAIN") ||
        !strcmp(g_curr_sub_mode_name, "SMD_AUTHOR_PLAY_INIT")))
        smbita_disc_cache_story_begin();
#ifdef SMBITA_PGO_GENERATE
    if (g_curr_sub_mode_name && !strcmp(g_curr_sub_mode_name, "SMD_AUTHOR_PLAY_MAIN"))
        story_profile_complete = 1;
#endif
    uint64_t started = smbita_load_prof_start();
    in_mode_tick = 1;
    smbita_dev_menu_tick();
    if(!smbita_dev_menu_paused())__real_mode_tick();
    pc_game_set_wide_mode(1);
    in_mode_tick = 0;
    smbita_gxm_texture_batch_end();
    const int opening_cutscene = g_curr_sub_mode_name &&
        !strcmp(g_curr_sub_mode_name, "SMD_AUTHOR_PLAY_MAIN");
    if (stage_warm_pending && g_curr_sub_mode_name &&
        (!strncmp(g_curr_sub_mode_name, "SMD_GAME_READY_", sizeof("SMD_GAME_READY_") - 1) ||
         opening_cutscene)) {
        stage_warm_pending = 0;
        const uint64_t warm_start = smbita_load_prof_start();
        const unsigned stage_lists = smbita_avdisp_warm_archive(stage_gma,
            (opening_cutscene ? 2560u : 1024u) * 1024u,
            (opening_cutscene ? 1024u : 384u) * 1024u);
        const unsigned background_lists = smbita_avdisp_warm_archive(g_bg_gma, 1536u * 1024u,
                                                                      384u * 1024u);
        if (warm_start) {
            char row[140];
            const int n = snprintf(row, sizeof row,
                "DL_WARM stage=%d stage_lists=%u bg_lists=%u us=%llu", current_stage_id,
                stage_lists, background_lists,
                (unsigned long long)(sceKernelGetSystemTimeWide() - warm_start));
            if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        }
    }
    smbita_load_prof_end(LOAD_MODE, started);
    smbita_gxm_workload_probe_update(current_stage_id, smbita_loaded_theme,
                                    g_curr_main_mode_name, g_curr_sub_mode_name);
    if (started) {
        smbita_load_prof_cache_ready(smbita_disc_cache_ready_bytes());
        smbita_load_prof_scene(smbita_dev_menu_paused()?"DEV_MENU":g_curr_main_mode_name,
                                        smbita_dev_menu_paused()?"STAGE_PICKER":g_curr_sub_mode_name,
                                        g_currently_visible_menu_screen);
    }
}

static SmbitaPlayClock play_clock;
static int play_catchup;
static int play_tick_stage, play_timing_stage;
static unsigned play_timing_frames, play_extra_ticks;
static int play_frame_extra;
static uint64_t play_timing_start;

int smbita_play_catchup_allowed(void) {
    return play_catchup && !smbita_dev_menu_paused() && g_curr_main_mode_name &&
        g_curr_sub_mode_name && !strcmp(g_curr_main_mode_name, "MD_GAME") &&
        !strcmp(g_curr_sub_mode_name, "SMD_GAME_PLAY_MAIN");
}

unsigned smbita_plan_play_ticks(int active) {
    play_frame_extra = 0;
    if (!play_catchup) return 1;
    const int playing = active && smbita_play_catchup_allowed();
    const uint64_t now = sceKernelGetSystemTimeWide();
    if (play_timing_stage != current_stage_id || !playing) {
        play_timing_start = now;
        play_timing_frames = play_extra_ticks = 0;
        play_timing_stage = current_stage_id;
    }
    if (playing && smbita_load_prof_enabled) {
        if (!play_timing_frames) play_timing_start = now;
        else if (play_timing_frames == 120) {
            char row[160];
            int n = snprintf(row, sizeof row,
                "PLAY_CLOCK stage=%d elapsed_us=%llu frames=%u ticks=%u extras=%u",
                current_stage_id, (unsigned long long)(now - play_timing_start),
                play_timing_frames, play_timing_frames + play_extra_ticks, play_extra_ticks);
            if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
            play_timing_frames = play_extra_ticks = 0;
            play_timing_start = now;
        }
        ++play_timing_frames;
    }
    play_tick_stage = current_stage_id;
    extern int smbita_gxm_minimap_refresh_deferred(void);
    return smbita_play_clock_ticks(&play_clock, now, current_stage_id, playing,
                                  !smbita_gxm_minimap_refresh_deferred());
}

int smbita_play_extra_allowed(void) {
    return play_tick_stage == current_stage_id && smbita_play_catchup_allowed();
}

void smbita_play_extra_tick(void) {
    ++play_extra_ticks;
    play_frame_extra = 1;
    /* Service sound after the extra simulation tick, before drawing the
     * world. A catch-up frame can otherwise spend 50 ms between refills. */
    extern void musyx_frame(void);
    musyx_frame();
}
int smbita_play_frame_extra(void) { return play_frame_extra; }

void __wrap_polydisp_main(void) {
    SmbitaRenderScope scope = smbita_render_prof_begin(LOAD_RENDER);
    smbita_render_math_begin();
    const int prepare_actor = g_curr_sub_mode_name && !smbita_dev_menu_paused() &&
        !strcmp(g_curr_sub_mode_name, "SMD_GAME_PLAY_MAIN");
    if (prepare_actor) smbita_actor_job_begin();
    __real_polydisp_main();
    if (prepare_actor) smbita_actor_job_end();
    smbita_render_math_end();
    smbita_gxm_world_end();
    smbita_render_prof_end(LOAD_RENDER, scope);
}

void __wrap_g_draw_minimap(void) {
    extern void smbita_scene_minimap_scope(int);
    extern int smbita_gxm_minimap_cache_available(void);
    render_end_frame();
    int deferred_world = smbita_gxm_minimap_cache_available();
    if (!deferred_world) smbita_gxm_world_end();
    smbita_scene_minimap_scope(1);
    __real_g_draw_minimap();
    smbita_scene_minimap_scope(0);
    if (deferred_world) smbita_gxm_world_end();
}

void __wrap_draw_ui(void) {
    smbita_touch_ui_begin();
    SmbitaRenderScope scope = smbita_render_prof_begin(LOAD_RENDER_UI);
    smbita_gxm_world_end();
    uint64_t sampled = smbita_hud_probe_begin();
    smbita_render_math_begin();
    __real_draw_ui();
    smbita_render_math_end();
    smbita_hud_probe_end(sampled);
    smbita_render_prof_end(LOAD_RENDER_UI,scope);
}

void __wrap_pool_tick(void) {
    if(smbita_dev_menu_paused())return;
    uint64_t started=smbita_load_prof_start();
    __real_pool_tick();
    smbita_load_prof_end(LOAD_POOL_TICK,started);
}

void __wrap_tick_events(void) {
    if(smbita_dev_menu_paused())return;
    smbita_cheats_step();
    uint64_t started=smbita_load_prof_start();
    __real_tick_events();
    smbita_load_prof_end(LOAD_EVENTS_TICK,started);
}

void __wrap_fn_1_D27E4(int mask) {
    if(smbita_dev_menu_paused())return;
    uint64_t started=smbita_load_prof_start();
    __real_fn_1_D27E4(mask);
    smbita_load_prof_end(LOAD_EVENT_CALLBACKS,started);
}
#endif

/* Minimal Vita platform hooks required by video_shim.c, button_prompts.c,
 * pc_quit.c, and pc_memcard_ui.c (replacing desktop SDL2 / file dialogs). */
static bool s_should_close = false;

#ifdef SMBITA_USE_GXM
static FILE *runtime_diagnostic_log;
void smbita_gxm_finish_diagnostics(FILE *);

static void finish_runtime_diagnostics(void) {
    FILE *log = runtime_diagnostic_log;
    runtime_diagnostic_log = NULL;
    if (!log) return;
    smbita_dev_benchmark_flush();
    smbita_cheats_clear_state();
    smbita_gxm_finish_diagnostics(log);
#ifdef SMBITA_PGO_GENERATE
    if (story_profile_complete) smbita_pgo_checkpoint(401);
#endif
    fflush(log);
}
#endif

void platform_poll_events(void) {
#ifdef __vita__
    /* Keep LiveArea peel and remote app close responsive. */
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
#endif
}

bool platform_should_close(void) {
    return s_should_close;
}

void platform_request_close(void) {
    s_should_close = true;
}

void platform_wait_until_ns(uint64_t target_ns) {
#ifdef __vita__
    extern uint64_t platform_get_time_ns(void);
    uint64_t now_ns = platform_get_time_ns();
    if (target_ns > now_ns) {
        uint64_t diff_us = (target_ns - now_ns) / 1000ULL;
        if (diff_us > 0) {
#ifdef SMBITA_USE_GXM
            const uint64_t started = sceKernelGetSystemTimeWide();
#endif
            sceKernelDelayThread((SceUInt)diff_us);
#ifdef SMBITA_USE_GXM
            const uint64_t elapsed = sceKernelGetSystemTimeWide() - started;
            smbita_hitch_span(LOAD_PACING, elapsed);
            if (smbita_load_prof_enabled) smbita_load_prof_add(LOAD_PACING, elapsed);
#endif
        }
    }
#else
    (void)target_ns;
#endif
}

char *fs_get_base_path(void) {
    /* Caller frees this buffer (matches SDL_GetBasePath / button_prompts.c). */
    const char *dir = SMBITA_DATA_DIR "/";
    size_t len = strlen(dir) + 1;
    char *copy = (char *)malloc(len);
    if (copy) memcpy(copy, dir, len);
    return copy;
}

int input_controller_type(void) {
    /* Select the PlayStation prompt layout with a physical Start button. */
    return 3;
}

#ifndef SMBITA_USE_GXM
void __wrap_draw_ui(void)
{
    smbita_touch_ui_begin();
    __real_draw_ui();
}
#endif

int smbita_boot_main_game(FILE *log, const char *iso_path) {
    if (log) {
        fprintf(log, "SMBITA Main Game boot starting (iso=%s)\n", iso_path);
        fflush(log);
    }

#ifdef __vita__
    smbita_setup_qa_saves();
    /* Respect PSVshell overclocks; boost ARM/Bus/GPU/XBAR to full stock max clocks
     * (without these, Vita defaults GPU/Bus to 111 MHz = literally half speed!). */
    if (scePowerGetArmClockFrequency() < 444) scePowerSetArmClockFrequency(444);
    if (scePowerGetBusClockFrequency() < 222) scePowerSetBusClockFrequency(222);
    if (scePowerGetGpuClockFrequency() < 222) scePowerSetGpuClockFrequency(222);
    if (scePowerGetGpuXbarClockFrequency() < 166) scePowerSetGpuXbarClockFrequency(166);
    if (log) fprintf(log,"SMBITA clocks ARM=%d bus=%d GPU=%d XBAR=%d MHz\n",
        scePowerGetArmClockFrequency(),scePowerGetBusClockFrequency(),
        scePowerGetGpuClockFrequency(),scePowerGetGpuXbarClockFrequency());
#endif

    /* Reserve 24 MiB GameCube RAM before VitaGL allocates its pools. */
#ifdef SMBITA_USE_GXM
    smbita_load_prof_init(log);
    FILE *capture_reference = smbita_open_setting("capture_effects_full.txt");
    if (capture_reference) {
        skip_blank_effect_capture = fgetc(capture_reference) != '1';
        fclose(capture_reference);
    }
    FILE *catchup = smbita_open_setting("play_catchup.txt");
    play_catchup = catchup && fgetc(catchup) == '1';
    if (catchup) fclose(catchup);
    if (play_catchup && log) fputs("SMBITA bounded 60 Hz PLAY catch-up enabled\n", log);
#endif
    if (gc_mem_init() != 0) {
        if (log) fprintf(log, "FATAL: gc_mem_init failed\n");
        return 10;
    }

    if (!platform_load_iso(iso_path)) {
        if (log) fprintf(log, "FATAL: failed to open %s\n", iso_path);
        smbita_show_disc_error();
        return 11;
    }
    if (log) fputs("SMBITA game ISO validated\n", log);

#ifndef SMBITA_USE_GXM
    if (smbita_vgl_init(log) != 0) {
        if (log) fprintf(log, "FATAL: VitaGL init failed\n");
        return 12;
    }
#endif

    smbita_gx_set_report(log);
#ifdef SMBITA_USE_GXM
    /* Optional immutable cache is read once before graphics/audio/game entry.
     * Gameplay texture creation does no cache I/O, and misses use the original. */
    smbita_texture_cache_start(SMBITA_DATA_DIR "/texture_cache.gtc");
    if(log) fprintf(log,"SMBITA GPU-ready texture startup cache %u bytes (8 MiB cap)\n",smbita_texture_cache_bytes);
#endif
    if (!render_init("gl", SMBITA_SCREEN_WIDTH, SMBITA_SCREEN_HEIGHT, true, 0)) {
        if (log) fprintf(log, "FATAL: render_init failed\n");
        return 13;
    }
#ifdef SMBITA_USE_GXM
    smbita_prepare_boot_art(platform_get_iso_archive(), log);
    runtime_diagnostic_log = log;
    atexit(finish_runtime_diagnostics);
#endif

#if defined(__vita__) && !defined(SMBITA_USE_GXM)
    /* Zero-lag analog feel: vglUseTripleBuffering(GL_FALSE) is now set before
     * vglInitExtended() in gx_program.c; disable vblank stall here too. */
    vglWaitVblankStart(GL_FALSE);
#endif

    if (!audio_init()) {
        if (log) fprintf(log, "WARN: audio_init failed\n");
    }
    input_init();
    smbita_controls_load();
    pc_font_ext_init(0);
#ifdef SMBITA_USE_GXM
    bool preload_available = smbita_disc_preload_start(iso_path);
    if (log) fprintf(log, "SMBITA disc preload worker %s\n", preload_available ? "ready" : "unavailable");
#endif

    if (log) {
        fprintf(log, "Entering _prolog()...\n");
        fflush(log);
    }

    _prolog();
    smbita_pgo_checkpoint(0);
#ifdef SMBITA_USE_GXM
    finish_runtime_diagnostics();
    smbita_release_boot_logos();
    smbita_render_jobs_stop();
    smbita_disc_preload_stop();
    smbita_texture_cache_stop();
    smbita_frame_log_stop();
#endif

    if (log) {
        fprintf(log, "_prolog() returned cleanly\n");
        fflush(log);
    }
    return 0;
}
