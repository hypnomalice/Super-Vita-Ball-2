#include "vita_load_prof.h"
#include "vita_config.h"

#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include <string.h>

extern int smbita_gxm_render_thread_owner(void) __attribute__((weak));
extern int smbita_gxm_render_thread_log(const char *, size_t) __attribute__((weak));

static int prof_render_owner(void) {
    return smbita_gxm_render_thread_owner && smbita_gxm_render_thread_owner();
}

/* The render thread only publishes complete rows. Storage can block this
 * worker for seconds without preventing the game from presenting frames. */
#define FRAME_LOG_ROWS 128u
#define FRAME_LOG_BATCH 8u
static struct {
    char text[SMBITA_FRAME_LOG_ROW];
    size_t length;
} frame_rows[FRAME_LOG_ROWS];
static atomic_uint frame_read, frame_written;
static atomic_bool frame_log_quit;
static unsigned frame_log_dropped;
static SceUID frame_log_thread = -1, frame_log_wake = -1;

static int write_frame_log(SceSize argc, void *argv) {
    (void)argc;
    (void)argv;
    SceUID file = -1;
    unsigned read = 0;
    char batch[FRAME_LOG_BATCH * SMBITA_FRAME_LOG_ROW];
    for (;;) {
        unsigned written = atomic_load_explicit(&frame_written, memory_order_acquire);
        if (read == written) {
            if (atomic_load_explicit(&frame_log_quit, memory_order_acquire)) break;
            unsigned timeout = 500000;
            sceKernelWaitSema(frame_log_wake, 1, &timeout);
            continue;
        }
        size_t length = 0;
        for (unsigned count = 0; count < FRAME_LOG_BATCH && read != written; ++count, ++read) {
            unsigned slot = read % FRAME_LOG_ROWS;
            memcpy(batch + length, frame_rows[slot].text, frame_rows[slot].length);
            length += frame_rows[slot].length;
        }
        atomic_store_explicit(&frame_read, read, memory_order_release);
        if (file < 0) {
            file = sceIoOpen(SMBITA_DATA_DIR "/frame_prof.txt", SCE_O_WRONLY | SCE_O_APPEND | SCE_O_CREAT, 0666);
        }
        if (file < 0) continue;
        size_t sent = 0;
        while (sent < length) {
            SceSSize n = sceIoWrite(file, batch + sent, length - sent);
            if (n <= 0) {
                sceIoClose(file);
                file = -1;
                break;
            }
            sent += (size_t)n;
        }
    }
    if (file >= 0) sceIoClose(file);
    return 0;
}

void smbita_frame_log_start(FILE *boot_log) {
    if (smbita_load_prof_disabled || frame_log_thread >= 0) return;
    atomic_store(&frame_read, 0);
    atomic_store(&frame_written, 0);
    atomic_store(&frame_log_quit, 0);
    frame_log_dropped = 0;
    frame_log_wake = sceKernelCreateSema("SMBITA profiler wake", 0, 0, 1, NULL);
    if (frame_log_wake >= 0) {
        frame_log_thread = sceKernelCreateThread("SMBITA profiler", write_frame_log,
                                                 0xA0, 32768, 0, 0, NULL);
        if (frame_log_thread >= 0 && sceKernelStartThread(frame_log_thread, 0, NULL) >= 0) return;
        if (frame_log_thread >= 0) sceKernelDeleteThread(frame_log_thread);
        sceKernelDeleteSema(frame_log_wake);
    }
    frame_log_thread = frame_log_wake = -1;
    if (boot_log) fputs("SMBITA frame log worker unavailable\n", boot_log);
}

void smbita_frame_log_submit(const char *line, size_t length) {
    if (smbita_load_prof_disabled) return;
    if (smbita_gxm_render_thread_log && smbita_gxm_render_thread_log(line, length)) return;
    if (frame_log_thread < 0) return;
    unsigned written = atomic_load_explicit(&frame_written, memory_order_relaxed);
    unsigned read = atomic_load_explicit(&frame_read, memory_order_acquire);
    if (written - read >= FRAME_LOG_ROWS) {
        ++frame_log_dropped;
        return;
    }
    unsigned slot = written % FRAME_LOG_ROWS;
    int n = snprintf(frame_rows[slot].text, sizeof frame_rows[slot].text, "%.*s log_dropped=%u\n",
                     (int)length, line, frame_log_dropped);
    if (n < 0 || (size_t)n >= sizeof frame_rows[slot].text) {
        ++frame_log_dropped;
        return;
    }
    frame_rows[slot].length = (size_t)n;
    atomic_store_explicit(&frame_written, written + 1, memory_order_release);
}

void smbita_frame_log_stop(void) {
    if (frame_log_thread < 0) return;
    atomic_store_explicit(&frame_log_quit, 1, memory_order_release);
    sceKernelSignalSema(frame_log_wake, 1);
    sceKernelWaitThreadEnd(frame_log_thread, NULL, NULL);
    sceKernelDeleteThread(frame_log_thread);
    sceKernelDeleteSema(frame_log_wake);
    frame_log_thread = frame_log_wake = -1;
}

void smbita_frame_log_wake_writer(void) {
    if (frame_log_wake>=0) sceKernelSignalSema(frame_log_wake,1);
}

/* Main-thread measurements. Several phases can nest, so their times overlap. */
static const char *const phase_names[LOAD_PHASE_COUNT] = {
    "iso", "lz", "mode_tick", "disc_queue", "render_world", "texture",
    "shader_cache", "shader_compile", "gxm_begin", "gxm_end",
    "display_queue", "vbo_wait", "rw_lights", "rw_shadows", "rw_dispatch",
    "rw_reflect", "rw_minimap", "rw_stage", "rw_bg", "rw_actors", "rw_effects",
    "rw_graph", "rw_items", "render_ui", "pool_tick", "tick_events", "event_callbacks",
    "shadow_ball", "shadow_items", "shadow_models", "shadow_bg", "efb_copy", "pacing",
    "rw_capture"
};

typedef struct {
    uint64_t us[LOAD_PHASE_COUNT];
    uint64_t read_peak_us;
    size_t read_bytes;
    char read_asset[81];
    unsigned reads;
} LoadSample;

int smbita_load_prof_enabled;
int smbita_load_prof_disabled;
/* ISO/pacing are written by the game thread. Only the GXM owner records
 * shader compilation and completed frames. Each counter has one consumer. */
static uint64_t hitch_iso, hitch_shader, hitch_pacing;
static SmbitaFrameHitch worst_hitches[10];
static unsigned hitch_count;

void smbita_hitch_span(SmbitaLoadPhase phase, uint64_t elapsed) {
    switch (phase) {
    case LOAD_ISO: hitch_iso += elapsed; break;
    case LOAD_SHADER_COMPILE: hitch_shader += elapsed; break;
    case LOAD_PACING: hitch_pacing += elapsed; break;
    default: break;
    }
}

uint64_t smbita_hitch_take(SmbitaLoadPhase phase) {
    uint64_t *value = phase == LOAD_ISO ? &hitch_iso :
        phase == LOAD_PACING ? &hitch_pacing : &hitch_shader;
    const uint64_t elapsed = *value;
    *value = 0;
    return elapsed;
}

static uint64_t hitch_duration(const SmbitaFrameHitch *f) {
    return f->producer_gap > f->gap ? f->producer_gap : f->gap;
}

void smbita_hitch_record(SmbitaFrameHitch frame, const char *main, const char *sub) {
    const unsigned capacity = sizeof worst_hitches / sizeof *worst_hitches;
    const uint64_t us = hitch_duration(&frame);
    if (us <= 35000 || (hitch_count == capacity && us <= hitch_duration(worst_hitches + capacity - 1)))
        return;
    if (hitch_count < capacity) ++hitch_count;
    unsigned index = hitch_count - 1;
    for (; index && us > hitch_duration(worst_hitches + index - 1); --index)
        worst_hitches[index] = worst_hitches[index - 1];
    snprintf(frame.scene, sizeof frame.scene, "%s/%s", main, sub);
    worst_hitches[index] = frame;
}

void smbita_hitch_dump(FILE *log) {
    if (!log) return;
    for (unsigned i = 0; i < hitch_count; ++i) {
        const SmbitaFrameHitch *f = worst_hitches + i;
        fprintf(log, "SMBITA hitch frame=%u stage_id=%d scene=%s submit_gap_ms=%.3f producer_gap_ms=%.3f "
                "shader_compile_ms=%.3f iso_ms=%.3f rt_wait_ms=%.3f core0_ms=%.3f core1_ms=%.3f swap_ms=%.3f\n",
                f->frame, f->stage, f->scene, f->gap / 1000.0, f->producer_gap / 1000.0,
                f->shader / 1000.0, f->iso / 1000.0, f->wait / 1000.0,
                f->core0 / 1000.0, f->core1 / 1000.0, f->swap / 1000.0);
    }
    fprintf(log, "SMBITA hitch summary recorded=%u threshold_ms=35\n", hitch_count);
    hitch_count = 0;
}

static LoadSample current, render_current, window, slowest;
uint64_t smbita_load_prof_pacing_us(void) {return window.us[LOAD_PACING];}
static const char *scene_main = "boot", *scene_sub = "boot";
static char slowest_main[40], slowest_sub[64];
static SmbitaLoadProfFrame render_profile;
static uint64_t last_present, slowest_us;
static unsigned scene_menu, slowest_frame, slowest_menu;
static uint64_t preload_worker_us;
static unsigned preload_reads, preload_fallbacks;
static unsigned cache_hits, cache_bytes, cache_ready;
static unsigned efb_empty_calls;
static uint64_t efb_empty_source_pixels, efb_empty_destination_pixels;

void smbita_load_prof_efb_fallback(unsigned source_pixels,unsigned destination_pixels) {
    if(!smbita_load_prof_enabled) return;
    ++efb_empty_calls;
    efb_empty_source_pixels+=source_pixels;
    efb_empty_destination_pixels+=destination_pixels;
}

void smbita_load_prof_init(FILE *boot_log) {
    FILE *flag = smbita_open_setting("load_prof.txt");
    if (!flag) return;
    /* Level 1 records frame/region timings. Level 2 also times individual
     * draws; the thousands of kernel clock reads change the sampled frame. */
    const int mode = fgetc(flag);
    fclose(flag);
    if (mode == '0') {
        smbita_load_prof_disabled = 1;
        if (boot_log) fputs("SMBITA load profiler disabled\n", boot_log);
        return;
    }
    smbita_load_prof_enabled = mode == '2' ? 2 : 1;
    flag = fopen(SMBITA_DATA_DIR "/core0_audit.txt", "r");
    smbita_core0_audit = flag && fgetc(flag) == '1';
    if (flag) fclose(flag);
    last_present = sceKernelGetSystemTimeWide();
    if (boot_log) fprintf(boot_log,"SMBITA load profiler v3 level %d (wall microseconds, background writes)\n",smbita_load_prof_enabled);
}

void smbita_load_prof_add(SmbitaLoadPhase phase, uint64_t elapsed) {
    LoadSample *sample = prof_render_owner() ? &render_current : &current;
    sample->us[phase] += elapsed;
}

/* Coarse region attribution. Reuse existing sampled backend timers; no
 * additional per-draw clocks, hashes, flushes or batching changes. */
typedef struct { uint64_t wall_us; SmbitaRegionSnapshot work; } RegionWork;
static RegionWork region_work[REGION_COUNT];
static SmbitaRegionSnapshot region_previous;
static uint64_t region_started;
static unsigned region_current;
int smbita_core0_audit;
unsigned smbita_actor_render_scope;
static struct {
    unsigned draws, bytes, max_bytes, decoded[LAVA_VERT_COUNT], max_strip[LAVA_VERT_COUNT];
} lava_draw[LAVA_DRAW_COUNT];
static struct { unsigned inputs, jobs, vertices; uint64_t wait_us; } actor_jobs[2];
static unsigned item_rays[ITEM_RAY_REASONS];
static unsigned whale_reuse[2];
static struct { unsigned lists, vertices, chunks; } dl_misses[REGION_COUNT][DL_REASON_COUNT];
static unsigned core0_audit_frame;

int smbita_dl_audit_sample(void) { return smbita_core0_audit && core0_audit_frame % 30u == 29u; }

unsigned smbita_graph_audit_armed;
static struct { uint32_t callback; unsigned nodes, draws; uint64_t us; } graph_callbacks[32];
static unsigned graph_callback_count;

uint64_t smbita_graph_audit_begin(void) {
    if (smbita_graph_audit_armed || region_current != REGION_GRAPH || !smbita_dl_audit_sample()) return 0;
    smbita_graph_audit_armed = 1;
    return sceKernelGetSystemTimeWide();
}

void smbita_graph_audit_end(uint32_t callback, uint64_t start) {
    const unsigned draws = smbita_graph_audit_armed - 1u;
    smbita_graph_audit_armed = 0;
    const uint64_t us = sceKernelGetSystemTimeWide() - start;
    unsigned i = 0;
    for (; i < graph_callback_count; ++i)
        if (graph_callbacks[i].callback == callback) break;
    if (i == graph_callback_count) {
        if (i == sizeof graph_callbacks / sizeof graph_callbacks[0]) return;
        graph_callbacks[i].callback = callback;
        ++graph_callback_count;
    }
    ++graph_callbacks[i].nodes;
    graph_callbacks[i].draws += draws;
    graph_callbacks[i].us += us;
}

int smbita_hud_probe_active;
static uint64_t hud_times[HUD_METRICS];
static unsigned hud_calls[HUD_METRICS];

uint64_t smbita_hud_probe_begin(void) {
    smbita_hud_probe_active = smbita_dl_audit_sample();
    if (!smbita_hud_probe_active) return 0;
    memset(hud_times, 0, sizeof hud_times);
    memset(hud_calls, 0, sizeof hud_calls);
    return sceKernelGetSystemTimeWide();
}

void smbita_hud_probe_note(unsigned phase, uint64_t started) {
    if (!started) return;
    hud_times[phase] += sceKernelGetSystemTimeWide() - started;
    ++hud_calls[phase];
}

void smbita_hud_probe_end(uint64_t started) {
    smbita_hud_probe_active = 0;
    if (!started) return;
    const uint64_t elapsed = sceKernelGetSystemTimeWide() - started;
    char row[320];
    int n = snprintf(row, sizeof row,
        "HUD_PROBE frame=%u total_us=%llu layout_us=%llu buffered_us=%llu"
        " gx_flush_us=%llu quad_us=%llu queue_us=%llu flushes=%u quads=%u queues=%u",
        core0_audit_frame + 1, (unsigned long long)elapsed,
        (unsigned long long)hud_times[HUD_LAYOUT], (unsigned long long)hud_times[HUD_BUFFERED],
        (unsigned long long)hud_times[HUD_GX_FLUSH], (unsigned long long)hud_times[HUD_QUAD],
        (unsigned long long)hud_times[HUD_RT_QUEUE], hud_calls[HUD_GX_FLUSH],
        hud_calls[HUD_QUAD], hud_calls[HUD_RT_QUEUE]);
    if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
}

enum { EVENT_AUDIT_SLOTS = 23, WATER_AUDIT_SOURCES = 24 };
static struct { const char *name; unsigned calls, active; uint64_t us; } event_audit[EVENT_AUDIT_SLOTS];
SmbitaWaterSource smbita_water_stream_source;
static struct {
    SmbitaWaterSource source;
    unsigned region, bytes, draws;
} water_stream[WATER_AUDIT_SOURCES];
static unsigned water_sources;
static unsigned water_pose_draws[2], water_pose_vertices[2];

void smbita_water_pose_note(int reused, unsigned vertices) {
    ++water_pose_draws[reused];
    water_pose_vertices[reused] += vertices;
}

int smbita_event_audit_sample(void) {
    extern int16_t current_stage_id __attribute__((weak));
    return smbita_dl_audit_sample() && &current_stage_id &&
        (current_stage_id == 14 || current_stage_id == 228);
}

void smbita_event_audit_note(unsigned slot, const char *name, int active, uint64_t elapsed) {
    if (slot >= EVENT_AUDIT_SLOTS) return;
    event_audit[slot].name = name;
    ++event_audit[slot].calls;
    event_audit[slot].active += active != 0;
    event_audit[slot].us += elapsed;
}

void smbita_water_stream_note(unsigned bytes) {
    const SmbitaWaterSource source = smbita_water_stream_source;
    unsigned i = 0;
    for (; i < water_sources; ++i) {
        if (water_stream[i].region == region_current &&
            water_stream[i].source.name == source.name &&
            water_stream[i].source.callback_offset == source.callback_offset) break;
    }
    if (i == water_sources) {
        if (i == WATER_AUDIT_SOURCES) return;
        water_stream[i].region = region_current;
        water_stream[i].source = source;
        ++water_sources;
    }
    ++water_stream[i].draws;
    water_stream[i].bytes += bytes;
}

void smbita_dl_audit_miss(unsigned blockers, unsigned vertices, unsigned chunks) {
    for (; blockers; blockers &= blockers - 1u) {
        unsigned reason = __builtin_ctz(blockers);
        ++dl_misses[region_current][reason].lists;
        dl_misses[region_current][reason].vertices += vertices;
        dl_misses[region_current][reason].chunks += chunks;
    }
}
static struct {
    unsigned shapes, reasons[ZGX_REASON_COUNT], lookup[3];
    unsigned stream_draws[6], stream_bytes[6];
} core0_audit[REGION_COUNT];

void smbita_core0_audit_shape(unsigned blockers) {
    if (!smbita_core0_audit) return;
    ++core0_audit[region_current].shapes;
    for (; blockers; blockers &= blockers - 1u)
        ++core0_audit[region_current].reasons[__builtin_ctz(blockers)];
}

void smbita_core0_audit_lookup(int result) {
    if (smbita_core0_audit) ++core0_audit[region_current].lookup[result + 1];
}

void smbita_core0_audit_stream(unsigned primitive, unsigned bytes, int deform) {
    if (!smbita_core0_audit || primitive > 4) return;
    unsigned type = deform ? 5 : primitive;
    ++core0_audit[region_current].stream_draws[type];
    core0_audit[region_current].stream_bytes[type] += bytes;
    unsigned source = &smbita_lava_wave_active ? smbita_lava_wave_active : 0;
    extern int16_t current_stage_id __attribute__((weak));
    if (source < LAVA_DRAW_COUNT && region_current == REGION_BACKGROUND &&
        (&current_stage_id && current_stage_id == 14)) {
        ++lava_draw[source].draws;
        lava_draw[source].bytes += bytes;
        if (bytes > lava_draw[source].max_bytes) lava_draw[source].max_bytes = bytes;
    }
}

void smbita_lava_audit_decode(unsigned path, unsigned count) {
    if (!smbita_core0_audit || !&smbita_lava_wave_active) return;
    unsigned source = smbita_lava_wave_active;
    if (!source || source >= LAVA_DRAW_COUNT) return;
    lava_draw[source].decoded[path] += count;
    if (count > lava_draw[source].max_strip[path]) lava_draw[source].max_strip[path] = count;
}

void smbita_actor_job_note(unsigned skin, unsigned count, unsigned split, uint64_t waited) {
    if (!smbita_core0_audit) return;
    actor_jobs[skin].inputs += count;
    actor_jobs[skin].jobs += split != 0;
    actor_jobs[skin].vertices += split;
    actor_jobs[skin].wait_us += waited;
}

void smbita_item_ray_note(unsigned reason) { ++item_rays[reason]; }

void smbita_whale_audit_reuse(unsigned pass) {
    if (smbita_core0_audit) ++whale_reuse[pass];
}
static const char *const region_names[REGION_COUNT]={
    "outside","world_other","lights","shadows","stage","background",
    "actors","effects","graph","items","minimap","ui","reflection","capture"
};

void smbita_core0_audit_end(void) {
    if (!smbita_core0_audit) return;
    unsigned frame = ++core0_audit_frame;
    if (frame % 30) return;
    for (unsigned i = 0; i < graph_callback_count; ++i) {
        char row[196];
        int n = snprintf(row, sizeof row, "GRAPH_CB frame=%u scene=%s/%s offset=%08x nodes=%u draws=%u us=%llu",
            frame, scene_main, scene_sub, graph_callbacks[i].callback, graph_callbacks[i].nodes,
            graph_callbacks[i].draws, (unsigned long long)graph_callbacks[i].us);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    memset(graph_callbacks, 0, graph_callback_count * sizeof graph_callbacks[0]);
    graph_callback_count = 0;
    for (unsigned i = 0; i < EVENT_AUDIT_SLOTS; ++i) {
        if (!event_audit[i].calls) continue;
        char row[256];
        int n = snprintf(row, sizeof row,
            "EVENT_TICK frame=%u scene=%s/%s slot=%u name=%s calls=%u us=%llu active=%u",
            frame, scene_main, scene_sub, i, event_audit[i].name, event_audit[i].calls,
            (unsigned long long)event_audit[i].us, event_audit[i].active);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    for (unsigned i = 0; i < water_sources; ++i) {
        const SmbitaWaterSource source = water_stream[i].source;
        char row[256];
        int n = snprintf(row, sizeof row,
            "WATER_STREAM frame=%u region=%s source=%s callback_offset=%08x draws=%u bytes=%u",
            frame, region_names[water_stream[i].region], source.name ? source.name : "-",
            source.callback_offset, water_stream[i].draws, water_stream[i].bytes);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    memset(event_audit, 0, sizeof event_audit);
    if (water_pose_draws[0] || water_pose_draws[1]) {
        char row[220];
        int n = snprintf(row, sizeof row,
            "WATER_POSE frame=%u built=%u reused=%u built_vertices=%u reused_vertices=%u",
            frame, water_pose_draws[0], water_pose_draws[1], water_pose_vertices[0], water_pose_vertices[1]);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        memset(water_pose_draws, 0, sizeof water_pose_draws);
        memset(water_pose_vertices, 0, sizeof water_pose_vertices);
    }
    memset(water_stream, 0, sizeof water_stream);
    water_sources = 0;
    for (unsigned i = 0; i < REGION_COUNT; ++i) {
        const unsigned *r = core0_audit[i].reasons, *l = core0_audit[i].lookup;
        const unsigned *d = core0_audit[i].stream_draws, *b = core0_audit[i].stream_bytes;
        if (!(core0_audit[i].shapes || b[0] || b[1] || b[2] || b[3] || b[4] || b[5])) continue;
        char row[768];
        int n = snprintf(row, sizeof row, "CORE0_AUDIT frame=%u scene=%s/%s region=%s shapes=%u"
            " no_packet=%u translucent=%u alpha=%u postmult=%u postadd=%u specular=%u callback=%u flag320=%u"
            " model_flags=%u bad_layer=%u other=%u capture=%u reject=%u hit=%u"
            " dynamic_draws=%u/%u/%u/%u/%u/%u dynamic_bytes=%u/%u/%u/%u/%u/%u",
            frame, scene_main, scene_sub, region_names[i], core0_audit[i].shapes,
            r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10],
            l[0], l[1], l[2], d[0],d[1],d[2],d[3],d[4],d[5], b[0],b[1],b[2],b[3],b[4],b[5]);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    static const char *const lava_names[LAVA_DRAW_COUNT] = {
        "outside", "fn_1_82204", "fn_1_82CDC", "bg_disp_base", "bg_lava_disp_scroll", "bg_lava_disp_setup"
    };
    for (unsigned i = 0; i < LAVA_DRAW_COUNT; ++i) {
        const unsigned *d = lava_draw[i].decoded, *m = lava_draw[i].max_strip;
        if (!lava_draw[i].draws && !(d[0] || d[1] || d[2] || d[3])) continue;
        char row[360];
        int n = snprintf(row, sizeof row,
            "LAVA_STREAM frame=%u source=%s draws=%u bytes=%u peak_draw_bytes=%u decoded=%u/%u/%u/%u max_strip=%u/%u/%u/%u",
            frame, lava_names[i], lava_draw[i].draws, lava_draw[i].bytes, lava_draw[i].max_bytes,
            d[0], d[1], d[2], d[3], m[0], m[1], m[2], m[3]);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    if (actor_jobs[0].inputs || actor_jobs[1].inputs) {
        char row[320];
        int n = snprintf(row, sizeof row,
            "ACTOR_VERTEX frame=%u skin_candidates=%u skin_jobs=%u skin_worker=%u skin_wait_us=%llu"
            " pack_candidates=%u pack_jobs=%u pack_worker=%u pack_wait_us=%llu",
            frame, actor_jobs[1].inputs, actor_jobs[1].jobs, actor_jobs[1].vertices,
            (unsigned long long)actor_jobs[1].wait_us,
            actor_jobs[0].inputs, actor_jobs[0].jobs, actor_jobs[0].vertices,
            (unsigned long long)actor_jobs[0].wait_us);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    if (whale_reuse[0] || whale_reuse[1]) {
        char row[100];
        int n = snprintf(row, sizeof row, "WHALE_BLANK frame=%u reflection=%u refraction=%u",
            frame, whale_reuse[0], whale_reuse[1]);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    unsigned ray_misses = 0;
    for (unsigned reason = ITEM_RAY_STAGE; reason < ITEM_RAY_REASONS; ++reason)
        ray_misses += item_rays[reason];
    if (ray_misses || item_rays[ITEM_RAY_HIT]) {
        char row[154];
        int n = snprintf(row, sizeof row,
            "ITEM_RAY frame=%u raycasts=%u reused=%u cold=%u prior=%u origin=%u group=%u skipped=%u",
            frame, ray_misses, item_rays[ITEM_RAY_HIT], item_rays[ITEM_RAY_STAGE],
            item_rays[ITEM_RAY_PRIOR], item_rays[ITEM_RAY_ORIGIN], item_rays[ITEM_RAY_GROUP],
            item_rays[ITEM_RAY_SKIPPED]);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    static const char *const dl_reasons[DL_REASON_COUNT] = {
        "pn", "pn_variable", "size", "vertex_color", "nonidentity_color", "flushed",
        "vertex_limit", "bucket_full", "static_vbo_full", "empty", "other", "cold"
    };
    for (unsigned region = 0; region < REGION_COUNT; ++region) {
        for (unsigned reason = 0; reason < DL_REASON_COUNT; ++reason) {
            if (!dl_misses[region][reason].lists) continue;
            char row[250];
            int n = snprintf(row, sizeof row,
                "DL_MISS frame=%u region=%s reason=%s lists=%u vertices=%u chunks=%u",
                frame, region_names[region], dl_reasons[reason], dl_misses[region][reason].lists,
                dl_misses[region][reason].vertices, dl_misses[region][reason].chunks);
            if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        }
    }
    memset(core0_audit, 0, sizeof core0_audit);
    memset(lava_draw, 0, sizeof lava_draw);
    memset(actor_jobs, 0, sizeof actor_jobs);
    memset(item_rays, 0, sizeof item_rays);
    memset(whale_reuse, 0, sizeof whale_reuse);
    memset(dl_misses, 0, sizeof dl_misses);
}

static unsigned phase_region(SmbitaLoadPhase phase) {
    switch(phase) {
    case LOAD_RENDER_LIGHTS:return REGION_LIGHTS;
    case LOAD_RENDER_SHADOWS:case LOAD_RENDER_SHADOW_BALL:case LOAD_RENDER_SHADOW_ITEMS:
    case LOAD_RENDER_SHADOW_MODELS:case LOAD_RENDER_SHADOW_BG:return REGION_SHADOWS;
    case LOAD_RENDER_STAGE:return REGION_STAGE;
    case LOAD_RENDER_BACKGROUND:return REGION_BACKGROUND;
    case LOAD_RENDER_ACTORS:return REGION_ACTORS;
    case LOAD_RENDER_EFFECTS:return REGION_EFFECTS;
    case LOAD_RENDER_GRAPH:return REGION_GRAPH;
    case LOAD_RENDER_ITEMS:return REGION_ITEMS;
    case LOAD_RENDER_MINIMAP:return REGION_MINIMAP;
    case LOAD_RENDER_UI:return REGION_UI;
    case LOAD_RENDER_REFLECTION:return REGION_REFLECTION;
    case LOAD_RENDER_CAPTURE:return REGION_CAPTURE;
    default:return REGION_WORLD;
    }
}

static void region_transition(unsigned next, uint64_t now) {
    SmbitaRegionSnapshot snapshot;
    smbita_gxm_prof_snapshot(&snapshot);
    RegionWork *work=&region_work[region_current];
    for(unsigned i=0;i<REGION_TIMERS;++i)
        work->work.timers[i]+=snapshot.timers[i]-region_previous.timers[i];
    for(unsigned i=0;i<REGION_COUNTS;++i)
        work->work.counts[i]+=snapshot.counts[i]-region_previous.counts[i];
    if(region_current!=REGION_OUTSIDE && region_started) work->wall_us+=now-region_started;
    region_previous=snapshot;region_started=now;region_current=next;
}

SmbitaRenderScope smbita_render_prof_begin(SmbitaLoadPhase phase) {
    SmbitaRenderScope scope={smbita_load_prof_start(),region_current};
    if(scope.started) region_transition(phase_region(phase),scope.started);
    return scope;
}

void smbita_render_prof_end(SmbitaLoadPhase phase, SmbitaRenderScope scope) {
    if(!scope.started) return;
    uint64_t now=sceKernelGetSystemTimeWide();
    current.us[phase]+=now-scope.started;
    region_transition(scope.previous,now);
}

int smbita_render_prof_in_stage(void) {
    return smbita_load_prof_enabled && region_current == REGION_STAGE;
}

void smbita_render_prof_flush(unsigned frame) {
    if(!smbita_load_prof_enabled) return;
    if (prof_render_owner()) return;
    region_transition(REGION_OUTSIDE,sceKernelGetSystemTimeWide());
    for(unsigned i=0;i<REGION_COUNT;++i) {
        const RegionWork *w=&region_work[i];
        if(!w->wall_us && !w->work.counts[REGION_INPUT_STATIC] &&
           !w->work.counts[REGION_INPUT_DYNAMIC] && !w->work.counts[REGION_SUBMIT_STATIC] &&
           !w->work.counts[REGION_SUBMIT_DYNAMIC]) continue;
        char row[768];
        int n=snprintf(row,sizeof row,"GXM region frame=%u name=%s wall_us=%llu in_s=%llu in_d=%llu v_s=%llu v_d=%llu gpu_s=%llu gpu_d=%llu gpu_v_s=%llu gpu_v_d=%llu u_fast=%llu u_api=%llu gxc_us=%llu dr_us=%llu fl_us=%llu tv_us=%llu dl_us=%llu",
            frame,region_names[i],(unsigned long long)w->wall_us,
            (unsigned long long)w->work.counts[REGION_INPUT_STATIC],(unsigned long long)w->work.counts[REGION_INPUT_DYNAMIC],
            (unsigned long long)w->work.counts[REGION_VERT_STATIC],(unsigned long long)w->work.counts[REGION_VERT_DYNAMIC],
            (unsigned long long)w->work.counts[REGION_SUBMIT_STATIC],(unsigned long long)w->work.counts[REGION_SUBMIT_DYNAMIC],
            (unsigned long long)w->work.counts[REGION_SUBVERT_STATIC],(unsigned long long)w->work.counts[REGION_SUBVERT_DYNAMIC],
            (unsigned long long)w->work.counts[REGION_UNIFORM_FAST],(unsigned long long)w->work.counts[REGION_UNIFORM_API],
            (unsigned long long)w->work.timers[REGION_GXC],(unsigned long long)w->work.timers[REGION_DR],
            (unsigned long long)w->work.timers[REGION_FL],(unsigned long long)w->work.timers[REGION_TV],
            (unsigned long long)w->work.timers[REGION_DL]);
        if(n>0 && n<(int)sizeof row) smbita_frame_log_submit(row,(size_t)n);
    }
    memset(region_work,0,sizeof region_work);
    /* Backend window counters reset immediately after this call. */
    memset(&region_previous,0,sizeof region_previous);region_started=0;
}
/* End coarse region attribution. */

static void update_peak_read(LoadSample *sample, uint64_t us, const char *asset) {
    if (us <= sample->read_peak_us) return;
    sample->read_peak_us = us;
    snprintf(sample->read_asset, sizeof sample->read_asset, "%.80s", asset ? asset : "");
}

void smbita_load_prof_read(uint64_t started, const char *asset, size_t bytes) {
    uint64_t elapsed = sceKernelGetSystemTimeWide() - started;
    smbita_hitch_span(LOAD_ISO, elapsed);
    if (!smbita_load_prof_enabled) return;
    current.us[LOAD_ISO] += elapsed;
    current.read_bytes += bytes;
    ++current.reads;
    update_peak_read(&current, elapsed, asset);
}

void smbita_load_prof_preload(uint64_t worker_us, int fallback) {
    if (!smbita_load_prof_enabled) return;
    preload_worker_us += worker_us;
    ++preload_reads;
    preload_fallbacks += fallback != 0;
}

void smbita_load_prof_cache_hit(unsigned bytes) {
    ++cache_hits;
    cache_bytes += bytes;
}

void smbita_load_prof_cache_ready(unsigned bytes) {
    cache_ready = bytes;
}

void smbita_load_prof_scene(const char *main_mode, const char *sub_mode, unsigned menu_screen) {
    if (main_mode) scene_main = main_mode;
    if (sub_mode) scene_sub = sub_mode;
    scene_menu = menu_screen;
}

void smbita_load_prof_take(SmbitaLoadProfFrame *frame) {
    memset(frame, 0, sizeof *frame);
    if (!smbita_load_prof_enabled) return;
    memcpy(frame->us, current.us, sizeof frame->us);
    frame->read_peak_us = current.read_peak_us;
    frame->read_bytes = current.read_bytes;
    frame->reads = current.reads;
    memcpy(frame->read_asset, current.read_asset, sizeof frame->read_asset);
    snprintf(frame->main_mode, sizeof frame->main_mode, "%s", scene_main);
    snprintf(frame->sub_mode, sizeof frame->sub_mode, "%s", scene_sub);
    frame->scene_menu = scene_menu;
    frame->preload_worker_us = preload_worker_us;
    frame->preload_reads = preload_reads;
    frame->preload_fallbacks = preload_fallbacks;
    frame->cache_hits = cache_hits;
    frame->cache_bytes = cache_bytes;
    frame->cache_ready = cache_ready;
    frame->efb_calls = efb_empty_calls;
    frame->efb_source = efb_empty_source_pixels;
    frame->efb_destination = efb_empty_destination_pixels;
    memset(&current, 0, sizeof current);
    preload_worker_us = preload_reads = preload_fallbacks = cache_hits = cache_bytes = efb_empty_calls = 0;
    efb_empty_source_pixels = efb_empty_destination_pixels = 0;
    region_transition(REGION_OUTSIDE, sceKernelGetSystemTimeWide());
    memset(region_work, 0, sizeof region_work);
}

void smbita_load_prof_receive(const SmbitaLoadProfFrame *frame) {
    if (!smbita_load_prof_enabled) return;
    for (unsigned phase = 0; phase < LOAD_PHASE_COUNT; ++phase) render_current.us[phase] += frame->us[phase];
    render_current.read_bytes += frame->read_bytes;
    render_current.reads += frame->reads;
    update_peak_read(&render_current, frame->read_peak_us, frame->read_asset);
    render_profile.preload_worker_us += frame->preload_worker_us;
    render_profile.preload_reads += frame->preload_reads;
    render_profile.preload_fallbacks += frame->preload_fallbacks;
    render_profile.cache_hits += frame->cache_hits;
    render_profile.cache_bytes += frame->cache_bytes;
    render_profile.cache_ready = frame->cache_ready;
    render_profile.efb_calls += frame->efb_calls;
    render_profile.efb_source += frame->efb_source;
    render_profile.efb_destination += frame->efb_destination;
    memcpy(render_profile.main_mode, frame->main_mode, sizeof render_profile.main_mode);
    memcpy(render_profile.sub_mode, frame->sub_mode, sizeof render_profile.sub_mode);
    render_profile.scene_menu = frame->scene_menu;
}

void smbita_load_prof_frame(unsigned frame, uint64_t now) {
    const int owner = prof_render_owner();
    LoadSample *sample = owner ? &render_current : &current;
    uint64_t elapsed = now - last_present;
    last_present = now;
    for (unsigned phase = 0; phase < LOAD_PHASE_COUNT; ++phase) {
        window.us[phase] += sample->us[phase];
    }
    window.reads += sample->reads;
    window.read_bytes += sample->read_bytes;
    update_peak_read(&window, sample->read_peak_us, sample->read_asset);
    if (elapsed > slowest_us) {
        slowest_us = elapsed;
        slowest_frame = frame;
        slowest = *sample;
        snprintf(slowest_main, sizeof slowest_main, "%s", owner ? render_profile.main_mode : scene_main);
        snprintf(slowest_sub, sizeof slowest_sub, "%s", owner ? render_profile.sub_mode : scene_sub);
        slowest_menu = owner ? render_profile.scene_menu : scene_menu;
    }
    memset(sample, 0, sizeof *sample);
}

#include "audio_mixer.h"
#include "audio_dsp.h"

__attribute__((no_profile_instrument_function))
size_t smbita_load_prof_format(char *line, size_t capacity) {
    const int owner = prof_render_owner();
    int n = snprintf(line, capacity, " load_prof=v3 scene=%s/%s menu=%u peak_frame=%u peak_us=%llu peak_scene=%s/%s peak_menu=%u",
            owner ? render_profile.main_mode : scene_main, owner ? render_profile.sub_mode : scene_sub,
            owner ? render_profile.scene_menu : scene_menu, slowest_frame, (unsigned long long)slowest_us,
            slowest_main[0] ? slowest_main : "boot", slowest_sub[0] ? slowest_sub : "boot", slowest_menu);
    size_t length = n > 0 && (size_t)n < capacity ? (size_t)n : 0;
    /* Each pair gives the window total and the value in the slowest frame. */
    for (unsigned phase = 0; phase < LOAD_PHASE_COUNT; ++phase) {
        if (length == 0) break;
        n = snprintf(line + length, capacity - length, " %s_us=%llu/%llu", phase_names[phase],
                (unsigned long long)window.us[phase], (unsigned long long)slowest.us[phase]);
        length = n > 0 && (size_t)n < capacity - length ? length + (size_t)n : 0;
    }
    if (length) {
        uint64_t covered=window.us[LOAD_RENDER_LIGHTS]+window.us[LOAD_RENDER_SHADOWS]+
            window.us[LOAD_RENDER_DISPATCH]+window.us[LOAD_RENDER_REFLECTION]+window.us[LOAD_RENDER_MINIMAP];
        uint64_t other=window.us[LOAD_RENDER]>covered ? window.us[LOAD_RENDER]-covered : 0;
        uint64_t leaves=window.us[LOAD_RENDER_STAGE]+window.us[LOAD_RENDER_BACKGROUND]+
            window.us[LOAD_RENDER_ACTORS]+window.us[LOAD_RENDER_EFFECTS]+
            window.us[LOAD_RENDER_GRAPH]+window.us[LOAD_RENDER_ITEMS]+window.us[LOAD_RENDER_CAPTURE];
        uint64_t scene_other=window.us[LOAD_RENDER_DISPATCH]>leaves ? window.us[LOAD_RENDER_DISPATCH]-leaves : 0;
        n=snprintf(line+length,capacity-length," rw_other_us=%llu rw_scene_other_us=%llu",
            (unsigned long long)other,(unsigned long long)scene_other);
        length=n>0 && (size_t)n<capacity-length ? length+(size_t)n : 0;
    }
    if (length) {
        n = snprintf(line + length, capacity - length,
                " iso_reads=%u/%u iso_bytes=%llu/%llu iso_peak_us=%llu iso_peak_asset=\"%.80s\" preload_reads=%u preload_worker_us=%llu preload_fallbacks=%u cache_hits=%u cache_bytes=%u cache_ready=%u",
                window.reads, slowest.reads, (unsigned long long)window.read_bytes,
                (unsigned long long)slowest.read_bytes,
                (unsigned long long)window.read_peak_us, window.read_asset,
                owner ? render_profile.preload_reads : preload_reads,
                (unsigned long long)(owner ? render_profile.preload_worker_us : preload_worker_us),
                owner ? render_profile.preload_fallbacks : preload_fallbacks,
                owner ? render_profile.cache_hits : cache_hits, owner ? render_profile.cache_bytes : cache_bytes,
                owner ? render_profile.cache_ready : cache_ready);
        length = n > 0 && (size_t)n < capacity - length ? length + (size_t)n : 0;
    }
    if(length) {
        n=snprintf(line+length,capacity-length," efb_empty=%u/%llu/%llu",
            owner ? render_profile.efb_calls : efb_empty_calls,
            (unsigned long long)(owner ? render_profile.efb_source : efb_empty_source_pixels),
            (unsigned long long)(owner ? render_profile.efb_destination : efb_empty_destination_pixels));
        length=n>0 && (size_t)n<capacity-length ? length+(size_t)n : 0;
    }
    if (length) {
        const SmbitaAudioQueueStats audio = smbita_audio_queue_profile();
        if (audio.count) {
            const double ms_per_sample = 1000.0 / ADSP_RATE;
            n = snprintf(line + length, capacity - length, " fill_ms=%.2f/%.2f/%.2f fill_n=%u",
                         audio.min * ms_per_sample, audio.sum * ms_per_sample / audio.count,
                         audio.max * ms_per_sample, audio.count);
            if (n > 0 && (size_t)n < capacity - length) length += (size_t)n;
        }
    }
    if (owner) {
        render_profile.preload_worker_us = render_profile.preload_reads = render_profile.preload_fallbacks = 0;
        render_profile.cache_hits = render_profile.cache_bytes = render_profile.efb_calls = 0;
        render_profile.efb_source = render_profile.efb_destination = 0;
    } else {
        efb_empty_calls=0;efb_empty_source_pixels=efb_empty_destination_pixels=0;
        preload_worker_us = 0;
        preload_reads = preload_fallbacks = 0;
        cache_hits = cache_bytes = 0;
    }
    memset(&window, 0, sizeof window);
    slowest_us = 0;
    return length;
}
