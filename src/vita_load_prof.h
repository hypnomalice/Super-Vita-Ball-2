#ifndef SMBITA_VITA_LOAD_PROF_H
#define SMBITA_VITA_LOAD_PROF_H

#include <stdint.h>
#include <stdio.h>
#include <psp2/kernel/processmgr.h>

typedef enum {
    LOAD_ISO, LOAD_LZ, LOAD_MODE, LOAD_DISC_QUEUE, LOAD_RENDER, LOAD_TEXTURE,
    LOAD_SHADER_CACHE, LOAD_SHADER_COMPILE, LOAD_GXM_BEGIN, LOAD_GXM_END,
    LOAD_DISPLAY_QUEUE, LOAD_VBO_WAIT,
    LOAD_RENDER_LIGHTS, LOAD_RENDER_SHADOWS, LOAD_RENDER_DISPATCH,
    LOAD_RENDER_REFLECTION, LOAD_RENDER_MINIMAP, LOAD_RENDER_STAGE,
    LOAD_RENDER_BACKGROUND, LOAD_RENDER_ACTORS, LOAD_RENDER_EFFECTS,
    LOAD_RENDER_GRAPH, LOAD_RENDER_ITEMS, LOAD_RENDER_UI,
    LOAD_POOL_TICK, LOAD_EVENTS_TICK, LOAD_EVENT_CALLBACKS,
    LOAD_RENDER_SHADOW_BALL, LOAD_RENDER_SHADOW_ITEMS, LOAD_RENDER_SHADOW_MODELS, LOAD_RENDER_SHADOW_BG,
    LOAD_EFB_COPY,
    LOAD_PACING,
    LOAD_RENDER_CAPTURE,
    LOAD_PHASE_COUNT
} SmbitaLoadPhase;

enum { REGION_OUTSIDE, REGION_WORLD, REGION_LIGHTS, REGION_SHADOWS, REGION_STAGE,
       REGION_BACKGROUND, REGION_ACTORS, REGION_EFFECTS, REGION_GRAPH, REGION_ITEMS,
       REGION_MINIMAP, REGION_UI, REGION_REFLECTION, REGION_CAPTURE, REGION_COUNT };
enum { REGION_GXC, REGION_DR, REGION_FL, REGION_TV, REGION_DL, REGION_TIMERS };
enum { REGION_INPUT_STATIC, REGION_INPUT_DYNAMIC, REGION_VERT_STATIC, REGION_VERT_DYNAMIC,
       REGION_SUBMIT_STATIC, REGION_SUBMIT_DYNAMIC, REGION_SUBVERT_STATIC, REGION_SUBVERT_DYNAMIC,
       REGION_UNIFORM_FAST, REGION_UNIFORM_API, REGION_COUNTS };
typedef struct { uint64_t timers[REGION_TIMERS], counts[REGION_COUNTS]; } SmbitaRegionSnapshot;
typedef struct { uint64_t started; unsigned previous; } SmbitaRenderScope;
void smbita_gxm_prof_snapshot(SmbitaRegionSnapshot *);
SmbitaRenderScope smbita_render_prof_begin(SmbitaLoadPhase phase);
void smbita_render_prof_end(SmbitaLoadPhase phase, SmbitaRenderScope scope);
void smbita_render_prof_flush(unsigned frame);
int smbita_render_prof_in_stage(void);
extern unsigned smbita_actor_render_scope;
extern unsigned smbita_graph_audit_armed;
uint64_t smbita_graph_audit_begin(void);
void smbita_graph_audit_end(uint32_t callback, uint64_t start);

enum { LAVA_DRAW_FOUNTAIN = 1, LAVA_DRAW_FIRE, LAVA_DRAW_BASE, LAVA_DRAW_SCROLL,
       LAVA_DRAW_SETUP, LAVA_DRAW_COUNT };
enum { LAVA_VERT_LIST_BULK, LAVA_VERT_LIST_SCALAR, LAVA_VERT_INDEXED,
       LAVA_VERT_PREPARED, LAVA_VERT_COUNT };
extern unsigned smbita_lava_wave_active __attribute__((weak));
void smbita_lava_audit_decode(unsigned path, unsigned count);
void smbita_actor_job_note(unsigned skin, unsigned count, unsigned split, uint64_t waited);
enum { ITEM_RAY_HIT, ITEM_RAY_STAGE, ITEM_RAY_PRIOR, ITEM_RAY_ORIGIN,
       ITEM_RAY_GROUP, ITEM_RAY_SKIPPED, ITEM_RAY_REASONS };
void smbita_item_ray_note(unsigned reason);
void smbita_whale_audit_reuse(unsigned pass);
enum {
    DL_PN, DL_PN_VARIABLE, DL_BYTES, DL_VERTEX_COLOR, DL_COLOR_NONIDENTITY,
    DL_FLUSHED, DL_VERTICES, DL_BUCKET, DL_POOL, DL_EMPTY, DL_OTHER, DL_COLD,
    DL_REASON_COUNT
};
void smbita_dl_audit_miss(unsigned blockers, unsigned vertices, unsigned chunks);
int smbita_dl_audit_sample(void);
int smbita_event_audit_sample(void);
void smbita_event_audit_note(unsigned slot, const char *name, int active, uint64_t elapsed);
typedef struct { const char *name; uint32_t callback_offset; } SmbitaWaterSource;
extern SmbitaWaterSource smbita_water_stream_source;
static inline int smbita_water_stream_sample(void) {
    extern int16_t current_stage_id __attribute__((weak));
    extern int smbita_core0_audit;
    return smbita_core0_audit && &current_stage_id && current_stage_id == 238 &&
        smbita_dl_audit_sample();
}
void smbita_water_stream_note(unsigned bytes);
unsigned smbita_render_frame_serial(void);
void smbita_water_pose_note(int reused, unsigned vertices);

enum { HUD_LAYOUT, HUD_BUFFERED, HUD_GX_FLUSH, HUD_QUAD, HUD_RT_QUEUE, HUD_METRICS };
extern int smbita_hud_probe_active;
uint64_t smbita_hud_probe_begin(void);
void smbita_hud_probe_end(uint64_t started);
void smbita_hud_probe_note(unsigned phase, uint64_t started);
static inline uint64_t smbita_hud_probe_clock(void) {
    return smbita_hud_probe_active ? sceKernelGetSystemTimeWide() : 0;
}
#define SMBITA_CORE0_STORY_UI_ALPHA (1u << 20)
extern int smbita_load_prof_enabled;
extern int smbita_load_prof_disabled;
extern int smbita_core0_audit;
extern unsigned smbita_core0_features(void) __attribute__((weak));
enum {
    SMBITA_CORE0_BULK_EFFECTS = 1u << 16,
    SMBITA_CORE0_ORDERED_ITEMS = 1u << 17,
    SMBITA_CORE0_PARK_RECEIVERS = 1u << 18,
    SMBITA_CORE0_STORY_RENDER = 1u << 19,
};
static inline int smbita_core0_feature(unsigned mask) {
    return smbita_core0_features && (smbita_core0_features() & mask);
}
enum {
    ZGX_NO_PACKET = 1u << 0, ZGX_TRANSLUCENT = 1u << 1, ZGX_ALPHA = 1u << 2,
    ZGX_POST_MULT = 1u << 3, ZGX_POST_ADD = 1u << 4, ZGX_SPECULAR = 1u << 5,
    ZGX_CALLBACK = 1u << 6, ZGX_FLAG_320 = 1u << 7, ZGX_MODEL_FLAGS = 1u << 8,
    ZGX_BAD_LAYER = 1u << 9, ZGX_OTHER = 1u << 10, ZGX_REASON_COUNT = 11
};
void smbita_core0_audit_shape(unsigned blockers);
void smbita_core0_audit_lookup(int result);
void smbita_core0_audit_stream(unsigned primitive, unsigned bytes, int deform);
void smbita_core0_audit_end(void);

void smbita_load_prof_init(FILE *boot_log);
void smbita_load_prof_add(SmbitaLoadPhase phase, uint64_t elapsed);
void smbita_load_prof_read(uint64_t started, const char *asset, size_t bytes);
void smbita_hitch_span(SmbitaLoadPhase phase, uint64_t elapsed);
uint64_t smbita_hitch_take(SmbitaLoadPhase phase);
typedef struct {
    uint64_t gap, producer_gap, iso, shader, wait, core0, core1, swap;
    unsigned frame;
    int stage;
    char scene[105];
} SmbitaFrameHitch;
void smbita_hitch_record(SmbitaFrameHitch frame, const char *main, const char *sub);
void smbita_hitch_dump(FILE *log);
void smbita_load_prof_preload(uint64_t worker_us, int fallback);
uint64_t smbita_load_prof_pacing_us(void);
void smbita_load_prof_cache_hit(unsigned bytes);
void smbita_load_prof_cache_ready(unsigned bytes);
void smbita_load_prof_efb_fallback(unsigned source_pixels, unsigned destination_pixels);
void smbita_load_prof_scene(const char *main_mode, const char *sub_mode, unsigned menu_screen);
typedef struct {
    uint64_t us[LOAD_PHASE_COUNT];
    uint64_t read_peak_us, preload_worker_us, efb_source, efb_destination;
    size_t read_bytes;
    unsigned reads, scene_menu, preload_reads, preload_fallbacks;
    unsigned cache_hits, cache_bytes, cache_ready, efb_calls;
    char main_mode[40], sub_mode[64], read_asset[81];
} SmbitaLoadProfFrame;
void smbita_load_prof_take(SmbitaLoadProfFrame *frame);
void smbita_load_prof_receive(const SmbitaLoadProfFrame *frame);
void smbita_load_prof_frame(unsigned frame, uint64_t now);
size_t smbita_load_prof_format(char *line, size_t capacity);

#define SMBITA_FRAME_LOG_ROW 2560
void smbita_frame_log_start(FILE *boot_log);
void smbita_frame_log_submit(const char *line, size_t length);
void smbita_frame_log_wake_writer(void);
void smbita_frame_log_stop(void);

static inline uint64_t smbita_load_prof_start(void) {
    return smbita_load_prof_enabled ? sceKernelGetSystemTimeWide() : 0;
}

static inline void smbita_load_prof_end(SmbitaLoadPhase phase, uint64_t started) {
    if (started) smbita_load_prof_add(phase, sceKernelGetSystemTimeWide() - started);
}

static inline void smbita_hitch_span_end(SmbitaLoadPhase phase, uint64_t started) {
    smbita_hitch_span(phase, sceKernelGetSystemTimeWide() - started);
}

typedef struct { uint64_t start; unsigned vertex_bytes; } SmbitaStoryDrawProbe;
SmbitaStoryDrawProbe smbita_story_draw_begin(void);
void smbita_story_draw_end(const char *component, SmbitaStoryDrawProbe probe);

#endif
