/* Direct native PS Vita sceGxm + vitaShaRK specialized-shader backend
 * implementing upstream gx_gpu.h (zero libvitaGL dependency). */
#include "gx_gpu.h"
#include "gx_alpha.h"
#include "gx_texture_mips.h"
#include "gx_bounds.h"
#include "gx_render_policy.h"
#include "gx_texture_cache.h"
#include "gx_particle_batch.h"
#include <malloc.h>
#include "vita_render_jobs.h"
#include "vita_disc_preload.h"
typedef struct GxmTexture GxmTexture;
#include "gx_gxm_thread_state.h"
#pragma weak smbita_game_data_bytes
#pragma weak smbita_render_job_hits
extern int smbita_present_shader_loading(uint32_t *pixels, unsigned pitch) __attribute__((weak));
int smbita_fidelity_scene_enabled;
int smbita_gear_packet_mode;
int smbita_prepared_gma_stage;
#include "gx_scene_quality.h"
static unsigned smbita_scene_quality;
static uint16_t smbita_scene_quality_stages[1000];
extern int16_t current_stage_id __attribute__((weak));
static int material_shader_unavailable;
unsigned smbita_scene_quality_for_stage(unsigned stage) {
    if (stage < sizeof smbita_scene_quality_stages / sizeof *smbita_scene_quality_stages &&
        smbita_scene_quality_stages[stage])
        return smbita_scene_quality_stages[stage] - 1u;
    return smbita_scene_quality;
}
unsigned smbita_scene_quality_mask(void) {
    if (rt_enabled) return 0;
    return smbita_scene_quality_for_stage(&current_stage_id ? (unsigned)current_stage_id : 0);
}
extern unsigned smbita_prepared_gma_hits __attribute__((weak));
static int gear_scope;
static int gear_accept, gear_sequence;
static void gear_drain(void);
static void gear_shutdown(void);
static void gear_report(void);

static const void *particle_models[16];
static unsigned particle_model_count,particle_prepared,particle_fallback;
static unsigned particle_rejections[PARTICLE_REASONS],particle_saved;
static uint64_t particle_prepare_us;
static int particle_enabled;
static unsigned native_3d_draws,native_ui_draws,reduced_ui_draws;
static int native_packets_enabled;
static int native_packet_stage;
static unsigned native_packet_hits, native_packet_misses, native_packet_blobs;
static int dev_stage_barrier;
int smbita_gxm_set_native_packets(int stage_id) {
    int old=native_packets_enabled;
    native_packet_stage=stage_id;
    native_packets_enabled=stage_id>0;
    return old;
}
extern unsigned smbita_material_cache_hits __attribute__((weak));
extern unsigned smbita_material_cache_misses __attribute__((weak));
extern unsigned smbita_material_cache_fallbacks __attribute__((weak));
extern unsigned g_smbita_particle_hint __attribute__((weak));
extern unsigned g_smbita_scene_stats[10] __attribute__((weak));
extern unsigned g_smbita_detail_lods __attribute__((weak));
extern unsigned g_smbita_detail_small __attribute__((weak));
extern unsigned g_smbita_detail_transforms __attribute__((weak));
extern unsigned g_smbita_join_saved __attribute__((weak));
extern unsigned g_smbita_face_pairs __attribute__((weak));
extern void smbita_world_select(unsigned stage, int all_stages) __attribute__((weak));
extern void smbita_world_atlas_prefetch(unsigned stage) __attribute__((weak));
extern void smbita_world_atlas_stop(void) __attribute__((weak));
extern unsigned smbita_world_stats[3] __attribute__((weak));
extern unsigned smbita_material_batch_stats[3] __attribute__((weak));
extern unsigned smbita_backdrop_stats[4] __attribute__((weak));
extern unsigned smbita_distant_liquid __attribute__((weak));
static unsigned cheap_liquid_draws;
static unsigned simple_water_materials;
void smbita_note_water_surface(void) { if (!rt_enabled) ++simple_water_materials; }
extern void smbita_backdrop_shutdown(void) __attribute__((weak));
extern void smbita_world_resident_vertices(unsigned out[2]) __attribute__((weak));
extern void smbita_town_select(int enabled) __attribute__((weak));
extern unsigned smbita_town_stats[2] __attribute__((weak));
extern int g_smbita_actor_reference __attribute__((weak));
void smbita_gxm_particle_register(const void *model) {
    for(unsigned i=0;i<particle_model_count;++i)if(particle_models[i]==model)return;
    if(model && particle_model_count<16)particle_models[particle_model_count++]=model;
}
int smbita_gxm_particle_registered(const void *model) {
    for(unsigned i=0;i<particle_model_count;++i)if(particle_models[i]==model)return 1;
    return 0;
}
#include "gx_cg_gen.h"
#include "gx_vitagl.h"
#include "vita_config.h"
#include "vita_load_prof.h"

#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <vitashark.h>

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "gx_uniform_plan.h"

#define FB_COUNT 3u
#define FB_W SMBITA_SCREEN_WIDTH
#define FB_H SMBITA_SCREEN_HEIGHT
#define FB_STRIDE ((FB_W + 63u) & ~63u)

#define DYN_RING_SLOTS 3u
#define DYN_VERTS_PER_SLOT 98304u
#define GXM_INDEX_VERTICES 65536u
#define STATIC_VBO_BYTES (12u * 1024u * 1024u)
#define STATIC_BOUNDS_CAP 4096u
#define TEX_HEAP_BYTES (48u * 1024u * 1024u)
#define BG_DEFAULT_W 720u
#define BG_DEFAULT_H 408u

static void flush_batch(void);
static void flush_vertex_batch(void);
static void platform_flush(void);
static void zgx_init_minimap_shader(void);
void smbita_gxm_zgx_invalidate(void);

#define VERT_CACHE_CAP 256u
#define FRAG_CACHE_CAP 512u
#define BLEND_VARIANTS_CAP 64u
#define BLEND_KEY_NO_COLOR_WRITES (1u << 31)
#define DEFER_FREE_CAP 256u
#define DEFER_RING 8u

typedef enum {
    DIAG_OFF, DIAG_BASELINE, DIAG_LINEAR32, DIAG_SWIZZLED32,
    DIAG_NO_ALPHA_TEST, DIAG_HALF_3D, DIAG_SOLID_3D, DIAG_MENU_BACKGROUND, DIAG_NO_MENU_DIM
} GxmDiagnosticMode;

static const char *const diagnostic_modes[] = {
    "off", "baseline", "linear32", "swizzled32", "no-alpha-test", "half-3d", "solid-3d", "menu-background",
    "no-menu-dim"
};

static struct {
    GxmDiagnosticMode mode;
    FILE *log;
    unsigned trace_frames[8], trace_count, pass, draw_3d, dropped;
    unsigned stage_trace, stage_trace_frames;
    int trace_current;
    int mask_menu_dim_color;
    uint64_t end_scene_us, display_queue_us;
} diagnostic;

enum { STAGE_RENDER_NORMAL, STAGE_RENDER_ALPHA_OFF, STAGE_RENDER_SOLID, STAGE_RENDER_SAFE_ALPHA };
typedef struct {
    const char *name;
    unsigned windows, render;
} StagePass;

static const StagePass stage_passes[] = {
    {"warmup", 4, STAGE_RENDER_NORMAL},
    {"baseline-first", 5, STAGE_RENDER_NORMAL},
    {"alpha-off", 5, STAGE_RENDER_ALPHA_OFF},
    {"baseline-middle", 5, STAGE_RENDER_NORMAL},
    {"solid", 5, STAGE_RENDER_SOLID},
    {"baseline-last", 5, STAGE_RENDER_NORMAL},
    {"complete", 0, STAGE_RENDER_NORMAL},
};

static const StagePass alpha_passes[] = {
    {"warmup", 4, STAGE_RENDER_NORMAL},
    {"baseline-first", 6, STAGE_RENDER_NORMAL},
    {"safe-alpha", 8, STAGE_RENDER_SAFE_ALPHA},
    {"baseline-last", 6, STAGE_RENDER_NORMAL},
    {"complete", 0, STAGE_RENDER_SAFE_ALPHA},
};

static const StagePass alpha_live_passes[] = {
    {"optimized", 0, STAGE_RENDER_SAFE_ALPHA},
};

static struct {
    const StagePass *passes;
    unsigned pass, windows, draws, alpha_elided, alpha_kept, blend_elided;
    unsigned alpha_zero, alpha_white, alpha_fast;
    int enabled, menu, live, active, whole_window, stage_id, in_stage1;
} stage_probe;
static int main_game_render;
static unsigned safe_scene_draws;

void smbita_gxm_diagnostic_menu_pass(unsigned pass) {
    flush_batch();
    diagnostic.pass = pass;
}


void smbita_gxm_diagnostic_dim_quad(int active) {
    if (diagnostic.mode != DIAG_NO_MENU_DIM) return;
    /* GXEnd leaves quads pending. Submit on both sides of the mask change. */
    if (!rt_enabled) render_end_frame();
    flush_batch();
    diagnostic.mask_menu_dim_color = active;
}

typedef struct GpuMem {
    SceUID uid;
    void *ptr;
    size_t size;
    uint32_t usse_offset;
    int kind; /* 0=normal, 1=v_usse, 2=f_usse */
} GpuMem;

typedef struct OverflowVertices {
    GpuMem memory;
    struct OverflowVertices *next;
} OverflowVertices;

/* Simple coalescing free-list allocator over a single 48 MiB GPU-mapped texture heap. */
typedef struct TexBlock {
    size_t offset;
    size_t size;
    int used;
    struct TexBlock *next;
} TexBlock;

struct GxmTexture {
    SceGxmTexture gxm_tex;
    void *data;
    size_t offset;
    size_t bytes;
    int w, h, mips, is_swizzled;
    SceGxmTextureFormat fmt;
    uint8_t min_alpha;
    SceGxmTextureAddrMode wrap_u, wrap_v;
    uint8_t wrap_known, filter_state;
    uint16_t failed_filters;
    unsigned revision;
    unsigned last_copy_frame;
    /* Optional offscreen RT for copy_tex targets */
    SceGxmRenderTarget *rt;
    SceGxmColorSurface surf;
    uint8_t rt_sampler_pending, rt_wrap_known, rt_filter_state, rt_async_handle;
    SceGxmTextureAddrMode rt_wrap_u, rt_wrap_v;
    atomic_bool rt_upload_pending;
    struct GxmTexture *next;
};

typedef struct { UniformPlan plan; unsigned words,frame,a,b; void *buffer; } SharedUniforms;
typedef struct { unsigned projection,lighting,fog; } UniformTags;

typedef struct {
    int used;
    uint64_t hash;
    GxVertKey key;
    SceGxmProgram *prog;
    SceGxmShaderPatcherId id;
    SceGxmVertexProgram *vprog;
    const SceGxmProgramParameter *u_proj, *u_mv, *u_nrm;
    const SceGxmProgramParameter *u_texmtx[8], *u_post[8];
    const SceGxmProgramParameter *u_mat, *u_amb;
    const SceGxmProgramParameter *u_lpos, *u_ldir, *u_lcos, *u_ldist, *u_lcol;
    uint32_t n_lpos, n_ldir, n_lcos, n_ldist, n_lcol;
    uint8_t texmtx_mask, post_mask;
    unsigned vertex_copy_bytes;
    UniformPlan uniforms;
    SharedUniforms shared;
} VertEntry;

typedef struct {
    uint32_t blend_key;
    const VertEntry *ve;
    SceGxmFragmentProgram *fprog;
} BlendVariant;

typedef struct {
    int used;
    uint64_t hash;
    uint64_t binary_hash;
    GxFragKey key;
    SceGxmProgram *prog;
    SceGxmShaderPatcherId id;
    const SceGxmProgramParameter *u_tev_c0, *u_tev_c1, *u_acmp_ref, *u_efb_scale;
    const SceGxmProgramParameter *u_reg, *u_konst, *u_imtx, *u_fog, *u_fog_color;
    uint32_t n_reg, n_konst, n_imtx;
    const SceGxmProgramParameter *u_texsize[8];
    uint8_t tex_mask;
    uint8_t texsize_mask;
    uint8_t has_unifs;
    BlendVariant blends[BLEND_VARIANTS_CAP];
    unsigned n_blends;
    UniformPlan uniforms;
    SharedUniforms shared;
} FragEntry;

typedef struct {
    void *fb_addr;
    unsigned frame;
} DisplayCbData;

typedef struct {
    const void *vertices;
    unsigned count;
    SmbitaBounds bounds;
    unsigned all_vertex_alpha_one;
} StaticBounds;

static atomic_uint display_callback_frame;
static atomic_uint display_set_errors;
static int rigid_audit_requested;
static unsigned whale_capture_skip;
unsigned smbita_world_benchmark_stage;
unsigned smbita_backdrop_benchmark_stage;
unsigned smbita_backdrop_detail_pixels = 10;
int smbita_ui_eye_space_enabled;
int smbita_native_minimap_enabled;
unsigned smbita_terrain_minimap_stage;
unsigned smbita_world_atlas_stage;
int smbita_world_atlas_all;

static struct {
    FILE *report;
    int ready;
    int in_scene;
    int frame_open;
    int vsync;
    atomic_uint errors;
    unsigned draws;
    uint64_t tex_bytes;

    /* GXM core objects */
    SceGxmContext *ctx;
    void *ctx_host_mem;
    GpuMem vdm_ring, vtx_ring, frag_ring, usse_ring;
    SceGxmRenderTarget *rt;
    GpuMem fb_mem[FB_COUNT];
    SceGxmColorSurface fb_surf[FB_COUNT];
    SceGxmSyncObject *fb_sync[FB_COUNT];
    unsigned fb_front, fb_back;
    volatile unsigned *fragment_notify;
    unsigned parameter_mib, queue_stalls, queue_tested, queue_gpu_pending;
    GpuMem depth_mem;
    SceGxmDepthStencilSurface depth_surf;

    /* Shader patcher */
    SceGxmShaderPatcher *patcher;
    GpuMem patch_buf, patch_vusse, patch_fusse;
    size_t patch_buf_pos, patch_vusse_pos, patch_fusse_pos;

    /* Built-in clear & blit shaders */
    SceGxmProgram *clear_vp_raw, *clear_fp_raw;
    SceGxmShaderPatcherId clear_vid, clear_fid;
    SceGxmVertexProgram *clear_vprog;
    SceGxmFragmentProgram *clear_fprog;
    const SceGxmProgramParameter *clear_u_col, *clear_u_z;

    SceGxmProgram *blit_vp_raw, *blit_fp_raw;
    SceGxmShaderPatcherId blit_vid, blit_fid;
    SceGxmVertexProgram *blit_vprog;
    SceGxmFragmentProgram *blit_fprog;
    const SceGxmProgramParameter *blit_u_uv;
    GpuMem quad_ndc_vbo;

    /* Dynamic & static vertex/index GPU memory */
    GpuMem dyn_vbo, dyn_rect, static_vbo, idx_linear, idx_quad;
    unsigned ring_frame[DYN_RING_SLOTS];
    OverflowVertices *overflow[DYN_RING_SLOTS];
    GpuMem shared_pool[DYN_RING_SLOTS];
    unsigned shared_cursor[DYN_RING_SLOTS];
    unsigned prof_batch_saved;
    unsigned prof_shader_reused, prof_shader_uniform_reused, prof_shader_lookups;
    unsigned ring_slot, dyn_vert_pos;
    atomic_size_t static_vbo_pos;
    unsigned static_vbo_generation;
    atomic_int static_vbo_full;
    StaticBounds static_bounds[STATIC_BOUNDS_CAP];
    SmbitaViewPlanes view_planes;
    float bounds_mv[16], bounds_proj[16];
    int has_bounds_matrix;
    unsigned prof_bounds_tested, prof_bounds_culled, prof_bounds_vertices;

    /* Texture heap */
    GpuMem tex_heap;
    TexBlock *tex_blocks;
    GxmTexture *textures;
    GxmTexture *bound[8];
    void *defer_free[DEFER_RING][DEFER_FREE_CAP];
    unsigned defer_free_n[DEFER_RING];

    /* Shader caches */
    VertEntry vcache[VERT_CACHE_CAP];
    FragEntry fcache[FRAG_CACHE_CAP];
    FragEntry *recent_fragment[64][2];
    unsigned vcache_count, fcache_count;

    /* Fast last-shader & GXM pipeline state cache */
    int has_last_sh;
    unsigned last_tc_serial;
    unsigned last_shader_serial;
    const GxTevConsts *last_shader_constants;
    int last_mode[4], last_tg[4], last_tg2[3], last_acmp[3];
    uint8_t last_fog_type, last_dclamp, last_rects, last_liquid;
    int last_alpha_elided;
    int last_alpha_strategy;
    uint32_t last_blend_key;
    VertEntry *last_ve;
    FragEntry *last_fe;
    SceGxmFragmentProgram *last_fp;
    SceGxmVertexProgram *bound_vp;
    SceGxmFragmentProgram *bound_fp;
    GxmTexture *bound_gxm_tex[8];

    /* Current GX render state */
    int vp_x, vp_y, vp_w, vp_h;
    int sc_on, sc_x, sc_y, sc_w, sc_h;
    int cull_mode;
    int depth_cmp, depth_func, depth_upd;
    int blend_type, blend_src, blend_dst, blend_op;
    SceGxmBlendInfo blend_info;
    uint32_t blend_key;
    uint64_t copy_ticket;
    size_t copy_sizes[8];

    /* Pending dynamic draw-call batch */
    int pend_active;
    int pend_prim, pend_no_cull;
    unsigned pend_start, pend_nverts;
    VertEntry *pend_ve;
    FragEntry *pend_fe;
    SceGxmFragmentProgram *pend_fp;
    unsigned pend_tc_serial, pend_tc_copied_serial;
    UniformTags pend_tags;
    int pend_has_rects;
    GxDrawConsts pend_dc;
    GxTevConsts pend_tc;
    GxmTexture *pend_tex[8];

    /* Profiler */
    uint64_t prof_last_us, prof_swap_us, prof_draw_us, prof_flush_us, prof_copy_us;
    unsigned prof_frames, prof_draws, prof_vcomp, prof_fcomp, prof_reads, prof_max_fverts, cur_fverts;
    unsigned prof_primitive_trimmed, prof_primitive_skipped;
    unsigned prof_static_hits, prof_dyn_hits;
    unsigned prof_stream_draws,prof_stream_vertices;
    unsigned prof_static_vertices, prof_dynamic_vertices;
    unsigned prof_static_submits, prof_dynamic_submits, prof_static_submit_vertices, prof_dynamic_submit_vertices;
} gxm;

/* Withdrawn after physical profiling: the direct per-vertex route increased
 * actor wall time despite reducing the later copy timer. */
enum { SMBITA_DIRECT_STREAM_ENABLED = 0 };
/* Keep the renderer on the ordinary GX path while the retained packets
 * still have a physical-hardware visual regression. */
const int g_smbita_zero_gx_enabled = 0;

enum { BG_PREFIX, BG_LOW, BG_FINAL };
enum { SCENE_720, SCENE_640, SCENE_544, SCENE_TIERS };
static const unsigned scene_sizes[SCENE_TIERS][2] = {{720,408}, {640,368}, {544,312}};
typedef struct {
    GpuMem prefix_color, prefix_depth, low_color, low_depth;
    SceGxmColorSurface prefix_surface, low_surface;
    SceGxmDepthStencilSurface prefix_ds, low_ds;
    SceGxmTexture prefix_tex, prefix_z, low_tex, low_z;
} BackgroundSlot;
static struct {
    int requested, enabled, phase, used, active, checking, whole_scene;
    unsigned automatic, requested_tier, active_tier;
    unsigned width, height, stride;
    BackgroundSlot slot[DYN_RING_SLOTS];
    BackgroundSlot alternate[SCENE_TIERS - 1][DYN_RING_SLOTS];
    SceGxmRenderTarget *target[SCENE_TIERS];
    SceGxmProgram *import_raw, *resolve_raw;
    SceGxmShaderPatcherId import_id, resolve_id;
    SceGxmFragmentProgram *import_program, *resolve_program;
    const SceGxmProgramParameter *resolve_mode;
    unsigned passes, low_draws, fallbacks, copies;
    uint64_t cpu_us;
} background;

static int minimap_cache_viewport(void);
static unsigned minimap_cache_target_size(void);
static int background_begin_scene(void);
static void background_select_resolution(unsigned tier);
static int background_init_without_showing_test(FILE *log);
static void background_shutdown(void);
static void background_finish(int with_background);

extern unsigned audio_underrun_count(void);
extern unsigned audio_dropped_ticks_count(void);
extern unsigned audio_qdropped_count(void);
extern unsigned g_smbita_gx_state_skips __attribute__((weak));
extern unsigned g_smbita_material_packets __attribute__((weak));
extern unsigned g_smbita_matrix_reused __attribute__((weak));
extern unsigned g_smbita_ui_fast_builds __attribute__((weak));
extern unsigned g_smbita_early_culled __attribute__((weak));
extern unsigned g_smbita_shader_structure_serial __attribute__((weak));
extern const GxTevConsts *const g_smbita_core_tev_constants __attribute__((weak));
extern const GxDrawConsts *const g_smbita_core_draw_constants __attribute__((weak));
extern unsigned g_smbita_projection_serial __attribute__((weak));
extern unsigned g_smbita_lighting_serial __attribute__((weak));
extern unsigned g_smbita_fog_serial __attribute__((weak));
static void flush_batch(void);
static void zgx_init_minimap_shader(void);
void smbita_gxm_zgx_invalidate(void);

static struct {
    int stage;
    char main[40], sub[64];
    uint64_t last_present;
} hitch_scene;
static int story_select_scene;

void smbita_gxm_workload_probe_update(int stage_id, int theme, const char *main_mode, const char *sub_mode) {
    hitch_scene.stage = stage_id;
    snprintf(hitch_scene.main, sizeof hitch_scene.main, "%s", main_mode && *main_mode ? main_mode : "boot");
    snprintf(hitch_scene.sub, sizeof hitch_scene.sub, "%s", sub_mode && *sub_mode ? sub_mode : "boot");
    story_select_scene = main_mode && sub_mode && !strcmp(main_mode, "MD_GAME") &&
        !strcmp(sub_mode, "SMD_GAME_SCENARIO_MAIN");
    /* The game identifies themes when loading the stage. Stage 348
     * (Revolution) uses the same Electric renderer as stage 331. */
    background.requested_tier = SCENE_720;
    if (main_mode && !strcmp(main_mode, "MD_GAME")) {
        if (sub_mode && !strcmp(sub_mode, "SMD_GAME_SCENARIO_MAIN"))
            background.requested_tier = SCENE_544;
        else if (theme == 0x20) background.requested_tier = SCENE_544; /* Whale */
        else if (theme == 0x11 || theme == 0x14 || theme == 0x16 || theme == 0x17)
            background.requested_tier = SCENE_640; /* Lava, Park, Space Colony, Electric */
    } else if (main_mode && !strcmp(main_mode, "MD_SEL")) {
        background.requested_tier = SCENE_544;
    } else if (main_mode && !strcmp(main_mode, "MD_AUTHOR")) {
        background.requested_tier = SCENE_640;
    }
    flush_batch();
    if(stage_id!=native_packet_stage || !sub_mode || strcmp(sub_mode,"SMD_GAME_PLAY_MAIN"))
        native_packets_enabled=0;
    int eligible=smbita_main_game_render_scene(main_mode) ||
        (smbita_core0_feature(SMBITA_CORE0_STORY_RENDER) && main_mode && !strcmp(main_mode, "MD_AUTHOR"));
    if(eligible!=main_game_render) gxm.has_last_sh=0;
    main_game_render=eligible;
    if (!rt_enabled) particle_model_count=0;
    if (diagnostic.stage_trace && stage_id == 1 && sub_mode &&
        strcmp(sub_mode, "SMD_GAME_PLAY_MAIN") == 0 && ++diagnostic.stage_trace_frames == 120u) {
        diagnostic.trace_current = 1;
        diagnostic.stage_trace = 0;
    }
    if (!stage_probe.enabled) return;
    int was_active = stage_probe.active;
    const char *expected = stage_probe.menu ? "SMD_SEL_NGC_MAIN" : "SMD_GAME_PLAY_MAIN";
    stage_probe.stage_id = stage_id;
    stage_probe.in_stage1 = stage_id==1 && sub_mode && strcmp(sub_mode,"SMD_GAME_PLAY_MAIN")==0;
    if (stage_probe.live) {
        stage_probe.active = sub_mode &&
            (strcmp(sub_mode, "SMD_SEL_NGC_MAIN") == 0 ||
             (stage_id == 1 && strcmp(sub_mode, "SMD_GAME_PLAY_MAIN") == 0));
    } else {
        stage_probe.active = (stage_probe.menu || stage_id == 1) && sub_mode && strcmp(sub_mode, expected) == 0;
    }
    if (stage_probe.active) return;
    if (was_active) gxm.has_last_sh = 0;
    if (stage_probe.passes[stage_probe.pass].windows == 0) {
        stage_probe.whole_window = 0;
        return;
    }
    stage_probe.pass = stage_probe.windows = 0;
    stage_probe.whole_window = 0;
}

static void stage_probe_next_window(void) {
    if (stage_probe.whole_window && stage_probe.passes[stage_probe.pass].windows &&
        ++stage_probe.windows == stage_probe.passes[stage_probe.pass].windows) {
        unsigned previous = stage_probe.passes[stage_probe.pass++].render;
        if (previous != stage_probe.passes[stage_probe.pass].render) gxm.has_last_sh = 0;
        stage_probe.windows = 0;
    }
    stage_probe.whole_window = stage_probe.active;
    stage_probe.draws = 0;
    stage_probe.alpha_elided = stage_probe.alpha_kept = 0;
    stage_probe.blend_elided = 0;
    stage_probe.alpha_zero = stage_probe.alpha_white = stage_probe.alpha_fast = 0;
}

static void diagnostic_begin(FILE *boot_log) {
    memset(&diagnostic, 0, sizeof diagnostic);
    FILE *config = smbita_open_setting("gxm_diag.txt");
    if (!config) return;

    char name[32] = {0};
    if (fscanf(config, "%31s", name) == 1) {
        for (unsigned i = 1; i < sizeof diagnostic_modes / sizeof diagnostic_modes[0]; ++i) {
            if (strcmp(name, diagnostic_modes[i]) == 0) diagnostic.mode = (GxmDiagnosticMode)i;
        }
    }
    while (diagnostic.trace_count < sizeof diagnostic.trace_frames / sizeof diagnostic.trace_frames[0] &&
           fscanf(config, "%u", &diagnostic.trace_frames[diagnostic.trace_count]) == 1) {
        ++diagnostic.trace_count;
    }
    fclose(config);
    if (diagnostic.mode == DIAG_OFF) {
        fprintf(boot_log, "Unknown GXM diagnostic mode '%s'\n", name);
        return;
    }
    fprintf(boot_log, "GXM diagnostic 20261208 mode=%s at %ux%u\n", name, FB_W, FB_H);
    FILE *stage_trace = fopen(SMBITA_DATA_DIR "/depth_trace.txt", "r");
    if (stage_trace) {
        diagnostic.stage_trace = 1;
        fclose(stage_trace);
    }
    if (diagnostic.trace_count || diagnostic.stage_trace) diagnostic.log = fopen(SMBITA_DATA_DIR "/gxm_draw_trace.txt", "w");
    if (diagnostic.log) fprintf(diagnostic.log, "diagnostic=20261208 mode=%s output=UCHAR4\n", name);
    if ((diagnostic.trace_count || diagnostic.stage_trace) && !diagnostic.log) fprintf(boot_log, "Could not open GXM draw trace\n");
    if (diagnostic.stage_trace) fputs("GXM one-frame Stage 1 depth trace armed after 120 gameplay frames\n", boot_log);
    for (unsigned i = 0; i < diagnostic.trace_count; ++i) {
        if (diagnostic.trace_frames[i] == 0) diagnostic.trace_current = 1;
    }
}

static void invalidate_bound_tex(const GxmTexture *t) {
    for (unsigned i = 0; i < 8; ++i) {
        if (!t || gxm.bound_gxm_tex[i] == t) gxm.bound_gxm_tex[i] = NULL;
    }
}

uint64_t g_smbita_prof_gxc_us = 0, g_smbita_prof_dl_us = 0, g_smbita_prof_au_us = 0, g_smbita_prof_tev_us = 0;
int g_smbita_prof_sample = 0;

void smbita_gx_set_report(FILE *report) { gxm.report = report; }
unsigned smbita_gx_errors(void) { return gxm.errors; }
uint64_t smbita_gx_texture_bytes(void) { return gxm.tex_bytes; }
unsigned smbita_gx_draw_count(void) { return gxm.draws; }

/* Zero-copy static VBO allocator for avdisp_shim's display-list cache. */
void *smbita_gxm_alloc_static_vbo(size_t bytes) {
    if (!gxm.ready || !gxm.static_vbo.ptr || bytes > STATIC_VBO_BYTES) return NULL;
    size_t aligned = (bytes + 15u) & ~15u;
    size_t offset = atomic_load_explicit(&gxm.static_vbo_pos, memory_order_relaxed);
    do {
        if (aligned > STATIC_VBO_BYTES - offset) {
            atomic_store_explicit(&gxm.static_vbo_full, 1, memory_order_relaxed);
            return NULL;
        }
    } while (!atomic_compare_exchange_weak_explicit(&gxm.static_vbo_pos, &offset, offset + aligned,
                                                    memory_order_relaxed, memory_order_relaxed));
    return (uint8_t *)gxm.static_vbo.ptr + offset;
}
unsigned smbita_gxm_static_vbo_generation(void) {
    return gxm.static_vbo_generation;
}

static StaticBounds static_bounds_make(const void *vertices, const float *source, unsigned count) {
    StaticBounds bounds = {.vertices = vertices, .count = count, .all_vertex_alpha_one = source && count};
    smbita_bounds_make(&bounds.bounds, source, count, 16u);
    for (unsigned v = 0; bounds.all_vertex_alpha_one && v < count; ++v) {
        uint32_t bits;
        memcpy(&bits, source + (size_t)v * 16u + 9u, sizeof bits);
        if (bits != 0x3f800000u) bounds.all_vertex_alpha_one = 0;
    }
    return bounds;
}

static void static_bounds_store(const StaticBounds *new_bounds) {
    unsigned base = (unsigned)(((uintptr_t)new_bounds->vertices >> 6) ^ new_bounds->count) & (STATIC_BOUNDS_CAP - 4u);
    for (unsigned i = base; i < base + 4u; ++i) {
        StaticBounds *b = &gxm.static_bounds[i];
        if (b->vertices && b->vertices != new_bounds->vertices) continue;
        *b = *new_bounds;
        return;
    }
    /* Hash-table collisions only lose an optimization, never geometry. */
}

void smbita_gxm_static_bounds(const void *vertices, const float *source, unsigned count) {
    const StaticBounds bounds = static_bounds_make(vertices, source, count);
    static_bounds_store(&bounds);
}

static int static_vertex_alpha_one(const GxDrawCall *draw) {
    unsigned count=(unsigned)draw->nverts;
    unsigned base=(unsigned)(((uintptr_t)draw->verts>>6)^count)&(STATIC_BOUNDS_CAP-4u);
    for(unsigned i=base;i<base+4u;++i) {
        const StaticBounds *b=gxm.static_bounds+i;
        if(b->vertices==draw->verts && b->count==count) return b->all_vertex_alpha_one!=0;
    }
    return 0;
}

static struct {
    const void *vertices;
    unsigned count, generation;
} early_bounds;

static int static_geometry_visible(const void *vertices, unsigned count,
                                    const float mv[16], const float proj[16], int *known) {
    *known = 0;
    unsigned base = (unsigned)(((uintptr_t)vertices >> 6) ^ count) & (STATIC_BOUNDS_CAP - 4u);
    for (unsigned i = base; i < base + 4u; ++i) {
        const StaticBounds *b = &gxm.static_bounds[i];
        if (b->vertices != vertices || b->count != count) continue;
        *known = 1;
        if (!gxm.has_bounds_matrix || memcmp(gxm.bounds_mv, mv, sizeof gxm.bounds_mv) ||
            memcmp(gxm.bounds_proj, proj, sizeof gxm.bounds_proj)) {
            memcpy(gxm.bounds_mv, mv, sizeof gxm.bounds_mv);
            memcpy(gxm.bounds_proj, proj, sizeof gxm.bounds_proj);
            smbita_bounds_planes(&gxm.view_planes, mv, proj);
            gxm.has_bounds_matrix = 1;
        }
        ++gxm.prof_bounds_tested;
        if (smbita_bounds_visible(&b->bounds, &gxm.view_planes)) return 1;
        ++gxm.prof_bounds_culled;
        gxm.prof_bounds_vertices += count;
        return 0;
    }
    return 1;
}

int smbita_gxm_early_visible(const void *vertices, unsigned count,
                            const float mv[16], const float proj[16]) {
    early_bounds.vertices = NULL;
    if (!gxm.ready) return 1;
    int known;
    int visible = static_geometry_visible(vertices, count, mv, proj, &known);
    if (visible && known) {
        early_bounds.vertices = vertices; early_bounds.count = count;
        early_bounds.generation = gxm.static_vbo_generation;
    }
    return visible;
}

static int static_draw_visible(const GxDrawCall *d) {
    const GxDrawConsts *c = d->dc;
    const void *verified = early_bounds.vertices;
    early_bounds.vertices = NULL;
    if (!c->mode[0] || c->mode[1]) return 1;
    if (verified == d->verts && early_bounds.count == (unsigned)d->nverts &&
        early_bounds.generation == gxm.static_vbo_generation && gxm.has_bounds_matrix &&
        !memcmp(gxm.bounds_mv, c->mv, sizeof c->mv) &&
        !memcmp(gxm.bounds_proj, c->proj, sizeof c->proj)) return 1;
    int known;
    return static_geometry_visible(d->verts, (unsigned)d->nverts, c->mv, c->proj, &known);
}

typedef struct {
    const char *where;
    int rc, w, h, mips, swizzled, use_mips;
    unsigned count;
} GxmRuntimeError;
static GxmRuntimeError gpu_errors[24];
static atomic_flag gpu_error_lock = ATOMIC_FLAG_INIT;
static atomic_uint gpu_error_overflow;

static void gxm_record_error(const char *where, int rc, const GxmTexture *texture, int use_mips) {
    atomic_fetch_add_explicit(&gxm.errors, 1, memory_order_relaxed);
    if (atomic_flag_test_and_set_explicit(&gpu_error_lock, memory_order_acquire)) {
        atomic_fetch_add_explicit(&gpu_error_overflow, 1, memory_order_relaxed);
        return;
    }
    const GxmRuntimeError error = {
        where, rc, texture ? texture->w : 0, texture ? texture->h : 0,
        texture ? texture->mips : 0, texture ? texture->is_swizzled : 0, use_mips, 1
    };
    GxmRuntimeError *entry = gpu_errors;
    for (; entry != gpu_errors + sizeof gpu_errors / sizeof *gpu_errors; ++entry) {
        if (!entry->where) { *entry = error; break; }
        if (entry->where == where && entry->rc == rc && entry->w == error.w &&
            entry->h == error.h && entry->mips == error.mips &&
            entry->swizzled == error.swizzled && entry->use_mips == use_mips) {
            ++entry->count;
            break;
        }
    }
    if (entry == gpu_errors + sizeof gpu_errors / sizeof *gpu_errors)
        atomic_fetch_add_explicit(&gpu_error_overflow, 1, memory_order_relaxed);
    atomic_flag_clear_explicit(&gpu_error_lock, memory_order_release);
}

static void gxm_fail(const char *where, int code) {
    if (gxm.ready) {
        gxm_record_error(where, code, NULL, 0);
        return;
    }
    atomic_fetch_add_explicit(&gxm.errors, 1, memory_order_relaxed);
    FILE *f = gxm.report ? gxm.report : stderr;
    fprintf(f, "GXM error at %s: 0x%08x\n", where, (unsigned)code);
    fflush(f);
}

static void gxm_dump_runtime_errors(FILE *log) {
    if (!log) return;
    for (unsigned i = 0; i < sizeof gpu_errors / sizeof *gpu_errors && gpu_errors[i].where; ++i) {
        const GxmRuntimeError *e = gpu_errors + i;
        fprintf(log, "GXM error at %s: 0x%08x count=%u", e->where, (unsigned)e->rc, e->count);
        if (e->w)
            fprintf(log, " size=%dx%d mips=%d swizzled=%d use_mips=%d",
                    e->w, e->h, e->mips, e->swizzled, e->use_mips);
        fputc('\n', log);
    }
    const unsigned dropped = atomic_load_explicit(&gpu_error_overflow, memory_order_relaxed);
    if (dropped) fprintf(log, "GXM error records coalescer overflow=%u\n", dropped);
    memset(gpu_errors, 0, sizeof gpu_errors);
    atomic_store_explicit(&gpu_error_overflow, 0, memory_order_relaxed);
}

static int gpu_alloc(GpuMem *m, SceKernelMemBlockType type, size_t size, int map_kind) {
    memset(m, 0, sizeof *m);
    size_t align = (type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW) ? (256u * 1024u) :
                   (type == SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW) ? (1024u * 1024u) : 4096u;
    size = (size + align - 1u) & ~(align - 1u);
    m->uid = sceKernelAllocMemBlock("smbita_gxm", type, (SceSize)size, NULL);
    if (m->uid < 0) { gxm_fail("sceKernelAllocMemBlock", m->uid); return 0; }
    int rc = sceKernelGetMemBlockBase(m->uid, &m->ptr);
    if (rc < 0) { sceKernelFreeMemBlock(m->uid); m->uid = -1; gxm_fail("GetMemBlockBase", rc); return 0; }
    m->size = size;
    m->kind = map_kind;
    if (map_kind == 1) {
        rc = sceGxmMapVertexUsseMemory(m->ptr, size, &m->usse_offset);
    } else if (map_kind == 2) {
        rc = sceGxmMapFragmentUsseMemory(m->ptr, size, &m->usse_offset);
    } else {
        rc = sceGxmMapMemory(m->ptr, size, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE);
    }
    if (rc < 0) {
        sceKernelFreeMemBlock(m->uid); m->uid = -1; m->ptr = NULL;
        gxm_fail("sceGxmMapMemory", rc);
        return 0;
    }
    return 1;
}

static void gpu_free(GpuMem *m) {
    if (!m->ptr) return;
    if (m->kind == 1) sceGxmUnmapVertexUsseMemory(m->ptr);
    else if (m->kind == 2) sceGxmUnmapFragmentUsseMemory(m->ptr);
    else sceGxmUnmapMemory(m->ptr);
    if (m->uid >= 0) sceKernelFreeMemBlock(m->uid);
    memset(m, 0, sizeof *m);
}

/* Shader patcher bump allocators */
static void *patch_host_alloc(void *ud, uint32_t size) { (void)ud; return malloc(size); }
static void patch_host_free(void *ud, void *mem) { (void)ud; free(mem); }
static void *patch_buf_alloc(void *ud, uint32_t size) {
    (void)ud;
    size_t p = (gxm.patch_buf_pos + 15u) & ~15u;
    if (p + size > gxm.patch_buf.size) return NULL;
    gxm.patch_buf_pos = p + size;
    return (uint8_t *)gxm.patch_buf.ptr + p;
}
static void patch_buf_free(void *ud, void *mem) { (void)ud; (void)mem; }
static void *patch_vusse_alloc(void *ud, uint32_t size, uint32_t *usse_offset) {
    (void)ud;
    size_t p = (gxm.patch_vusse_pos + 15u) & ~15u;
    if (p + size > gxm.patch_vusse.size) return NULL;
    gxm.patch_vusse_pos = p + size;
    *usse_offset = gxm.patch_vusse.usse_offset + (uint32_t)p;
    return (uint8_t *)gxm.patch_vusse.ptr + p;
}
static void patch_vusse_free(void *ud, void *mem) { (void)ud; (void)mem; }
static void *patch_fusse_alloc(void *ud, uint32_t size, uint32_t *usse_offset) {
    (void)ud;
    size_t p = (gxm.patch_fusse_pos + 15u) & ~15u;
    if (p + size > gxm.patch_fusse.size) return NULL;
    gxm.patch_fusse_pos = p + size;
    *usse_offset = gxm.patch_fusse.usse_offset + (uint32_t)p;
    return (uint8_t *)gxm.patch_fusse.ptr + p;
}
static void patch_fusse_free(void *ud, void *mem) { (void)ud; (void)mem; }

/* Texture heap allocator */
static void *tex_heap_alloc(size_t size, size_t *out_off) {
    size = (size + 15u) & ~15u;
    for (TexBlock *b = gxm.tex_blocks; b; b = b->next) {
        if (!b->used && b->size >= size) {
            if (b->size >= size + 64u) {
                TexBlock *rem = malloc(sizeof *rem);
                if (rem) {
                    rem->offset = b->offset + size;
                    rem->size = b->size - size;
                    rem->used = 0;
                    rem->next = b->next;
                    b->size = size;
                    b->next = rem;
                }
            }
            b->used = 1;
            if (out_off) *out_off = b->offset;
            return (uint8_t *)gxm.tex_heap.ptr + b->offset;
        }
    }
    return NULL;
}

static void tex_heap_free_now(void *ptr) {
    if (!ptr || !gxm.tex_heap.ptr) return;
    size_t off = (size_t)((uint8_t *)ptr - (uint8_t *)gxm.tex_heap.ptr);
    TexBlock *prev = NULL;
    for (TexBlock *b = gxm.tex_blocks; b; prev = b, b = b->next) {
        if (b->offset == off) {
            b->used = 0;
            if (b->next && !b->next->used) {
                TexBlock *n = b->next;
                b->size += n->size;
                b->next = n->next;
                free(n);
            }
            if (prev && !prev->used) {
                prev->size += b->size;
                prev->next = b->next;
                free(b);
            }
            return;
        }
    }
}

static void tex_heap_defer_free(void *ptr) {
    if (!ptr) return;
    unsigned slot = gxm.prof_frames % DEFER_RING;
    if (gxm.defer_free_n[slot] < DEFER_FREE_CAP) {
        gxm.defer_free[slot][gxm.defer_free_n[slot]++] = ptr;
    } else {
        sceGxmFinish(gxm.ctx);
        tex_heap_free_now(ptr);
    }
}

static void flush_deferred_frees(unsigned slot) {
    for (unsigned i = 0; i < gxm.defer_free_n[slot]; ++i) {
        tex_heap_free_now(gxm.defer_free[slot][i]);
    }
    gxm.defer_free_n[slot] = 0;
}

static void display_cb(const void *data) {
    const DisplayCbData *d = (const DisplayCbData *)data;
    SceDisplayFrameBuf fb;
    memset(&fb, 0, sizeof fb);
    fb.size = sizeof fb;
    fb.base = d->fb_addr;
    fb.pitch = FB_STRIDE;
    fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    fb.width = FB_W;
    fb.height = FB_H;
    if (sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0)
        atomic_fetch_add_explicit(&display_set_errors, 1, memory_order_relaxed);
    /* Frame rate is paced to 60 Hz by platform_wait_until_ns(); avoid forcing 30/20 FPS vblank drops. */
    atomic_store_explicit(&display_callback_frame, d->frame, memory_order_release);
}

int smbita_gxm_present_boot_card(const uint32_t *pixels, unsigned width, unsigned height) {
    /* Boot runs before the first queued GXM frame. Present directly from an
     * idle display buffer so the cards need no GPU scene, texture or shader. */
    if (!pixels || !width || !height || !gxm.ready || gxm.frame_open || gxm.in_scene || gxm.prof_frames)
        return 0;
    const unsigned dest_w = width * FB_H > height * FB_W ? FB_W : width * FB_H / height;
    const unsigned dest_h = width * FB_H > height * FB_W ? height * FB_W / width : FB_H;
    if (!dest_w || !dest_h) return 0;
    const unsigned left = (FB_W - dest_w) / 2, top = (FB_H - dest_h) / 2;
    const uint32_t background_color = pixels[0] | 0xff000000u;
    uint32_t *base = gxm.fb_mem[gxm.fb_back].ptr;
    for (unsigned y = 0; y < FB_H; ++y) {
        uint32_t *row = base + y * FB_STRIDE;
        if (y < top || y >= top + dest_h) {
            for (unsigned x = 0; x < FB_W; ++x) row[x] = background_color;
            continue;
        }
        const uint32_t *src = pixels + ((y - top) * height / dest_h) * width;
        for (unsigned x = 0; x < left; ++x) row[x] = background_color;
        if (dest_w == width) memcpy(row + left, src, width * sizeof *src);
        else for (unsigned x = 0; x < dest_w; ++x) row[left + x] = src[x * width / dest_w];
        for (unsigned x = left + dest_w; x < FB_W; ++x) row[x] = background_color;
    }
    const SceDisplayFrameBuf fb = {.size = sizeof fb, .base = base, .pitch = FB_STRIDE,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = FB_W, .height = FB_H};
    const int rc = sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    if (rc < 0) { gxm_fail("Startup card display", rc); return 0; }
    sceDisplayWaitVblankStart();
    gxm.fb_front = gxm.fb_back;
    gxm.fb_back = (gxm.fb_back + 1) % FB_COUNT;
    return 1;
}

static void apply_viewport_scissor(void) {
    if (!gxm.in_scene || minimap_cache_viewport()) return;
    int low = background.enabled && background.phase == BG_LOW;
    unsigned target_w = low ? background.width : FB_W;
    unsigned target_h = low ? background.height : FB_H;
    float sx = (float)target_w / FB_W, sy = (float)target_h / FB_H;
    float x_scale = (float)gxm.vp_w * 0.5f * sx;
    float x_off = (float)gxm.vp_x * sx + x_scale;
    /* GL bottom-left viewport Y -> GXM top-left Y, negative y_scale keeps NDC Y+ up */
    float y_top = (float)(FB_H - (gxm.vp_y + gxm.vp_h));
    float y_scale = -(float)gxm.vp_h * 0.5f * sy;
    float y_off = (y_top + (float)gxm.vp_h * 0.5f) * sy;
    sceGxmSetViewport(gxm.ctx, x_off, x_scale, y_off, y_scale, 0.0f, 1.0f);

    if (gxm.sc_on) {
        int x0 = (int)floorf(gxm.sc_x * sx);
        int y0 = (int)floorf((FB_H - (gxm.sc_y + gxm.sc_h)) * sy);
        int x1 = (int)ceilf((gxm.sc_x + gxm.sc_w) * sx) - 1;
        int y1 = (int)ceilf((FB_H - gxm.sc_y) * sy) - 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= (int)target_w) x1 = (int)target_w - 1;
        if (y1 >= (int)target_h) y1 = (int)target_h - 1;
        if (x0 <= x1 && y0 <= y1) {
            sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_OUTSIDE, (uint32_t)x0, (uint32_t)y0, (uint32_t)x1, (uint32_t)y1);
        } else {
            sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_OUTSIDE, 0, 0, 0, 0);
        }
    } else {
        sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, target_w - 1, target_h - 1);
    }
}

static void apply_depth_cull(void) {
    if (!gxm.in_scene) return;
    static const SceGxmDepthFunc dfuncs[8] = {
        SCE_GXM_DEPTH_FUNC_NEVER, SCE_GXM_DEPTH_FUNC_LESS, SCE_GXM_DEPTH_FUNC_EQUAL,
        SCE_GXM_DEPTH_FUNC_LESS_EQUAL, SCE_GXM_DEPTH_FUNC_GREATER, SCE_GXM_DEPTH_FUNC_NOT_EQUAL,
        SCE_GXM_DEPTH_FUNC_GREATER_EQUAL, SCE_GXM_DEPTH_FUNC_ALWAYS
    };
    SceGxmDepthFunc f = gxm.depth_cmp ? dfuncs[gxm.depth_func & 7] : SCE_GXM_DEPTH_FUNC_ALWAYS;
    sceGxmSetFrontDepthFunc(gxm.ctx, f);
    sceGxmSetBackDepthFunc(gxm.ctx, f);
    SceGxmDepthWriteMode wm = gxm.depth_upd ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, wm);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, wm);
    /* Match render_opengl.c glFrontFace(GL_CW) + negative y_scale */
    SceGxmCullMode cm = (gxm.cull_mode == GX_CULL_NONE) ? SCE_GXM_CULL_NONE :
                        (gxm.cull_mode == GX_CULL_FRONT) ? SCE_GXM_CULL_CW : SCE_GXM_CULL_CCW;
    sceGxmSetCullMode(gxm.ctx, cm);
}

static void ensure_scene(int load_prev) {
    if (gxm.in_scene) return;
    if (!gxm.frame_open) {
        background_select_resolution(background.requested_tier);
        /* Each slot has its own completion word, so a later frame cannot skip a
         * notification value while the CPU waits to recycle vertices/constants. */
        unsigned previous = gxm.ring_frame[gxm.ring_slot];
        if (previous) {
            if (gxm.fragment_notify) {
                volatile unsigned *done = gxm.fragment_notify + gxm.ring_slot;
                if (*done != previous) {
                    uint64_t started = smbita_load_prof_start();
                    SceGxmNotification wait = { done, previous };
                    if (sceGxmNotificationWait(&wait) < 0) sceGxmFinish(gxm.ctx);
                    smbita_load_prof_end(LOAD_VBO_WAIT, started);
                }
            } else {
                sceGxmFinish(gxm.ctx);
            }
        }
        while (gxm.overflow[gxm.ring_slot]) {
            OverflowVertices *old = gxm.overflow[gxm.ring_slot];
            gxm.overflow[gxm.ring_slot] = old->next;
            gpu_free(&old->memory);
            free(old);
        }
        gxm.shared_cursor[gxm.ring_slot]=0;
        gxm.frame_open = 1;
    }
    if (background.enabled) {
        background_begin_scene();
        return;
    }
    sceGxmDepthStencilSurfaceSetForceLoadMode(&gxm.depth_surf,
        load_prev ? SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED : SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(&gxm.depth_surf, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    uint64_t started = smbita_load_prof_start();
    int rc = sceGxmBeginScene(
        gxm.ctx, 0, gxm.rt, NULL, NULL,
        gxm.fb_sync[gxm.fb_back],
        &gxm.fb_surf[gxm.fb_back],
        &gxm.depth_surf);
    smbita_load_prof_end(LOAD_GXM_BEGIN, started);
    if (rc < 0) { gxm_fail("sceGxmBeginScene", rc); return; }
    gxm.in_scene = 1;
    gxm.bound_vp = NULL; gxm.bound_fp = NULL;
    memset(gxm.bound_gxm_tex, 0, sizeof gxm.bound_gxm_tex);
    apply_viewport_scissor();
    apply_depth_cull();
}

static void init_builtin_shaders(void) {
    static const char *clear_vs =
        "void main(float2 a_pos, uniform float u_z, out float4 o_pos : POSITION) {\n"
        "  o_pos = float4(a_pos, u_z, 1.0f);\n"
        "}\n";
    static const char *clear_fs =
        "half4 main(uniform float4 u_col) : COLOR { return (half4)u_col; }\n";
    static const char *blit_vs =
        "void main(float2 a_pos, uniform float4 u_uv, out float4 o_pos : POSITION, out float2 o_uv : TEXCOORD0) {\n"
        "  o_pos = float4(a_pos, 0.5f, 1.0f);\n"
        "  float2 t = a_pos * 0.5f + 0.5f;\n"
        "  o_uv = lerp(u_uv.xy, u_uv.zw, t);\n"
        "}\n";
    static const char *blit_fs =
        "half4 main(float2 v_uv : TEXCOORD0, uniform sampler2D u_tex : TEXUNIT0) : COLOR {\n"
        "  return (half4)tex2D(u_tex, v_uv);\n"
        "}\n";

    gxm.clear_vp_raw = smbita_cg_compile_or_load(0, smbita_cg_hash_bytes(clear_vs, strlen(clear_vs)), clear_vs, gxm.report);
    gxm.clear_fp_raw = smbita_cg_compile_or_load(1, smbita_cg_hash_bytes(clear_fs, strlen(clear_fs)), clear_fs, gxm.report);
    sceGxmShaderPatcherRegisterProgram(gxm.patcher, gxm.clear_vp_raw, &gxm.clear_vid);
    sceGxmShaderPatcherRegisterProgram(gxm.patcher, gxm.clear_fp_raw, &gxm.clear_fid);
    const SceGxmProgramParameter *cp = sceGxmProgramFindParameterByName(gxm.clear_vp_raw, "a_pos");
    SceGxmVertexAttribute ca = {0, 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 2, (uint16_t)sceGxmProgramParameterGetResourceIndex(cp)};
    SceGxmVertexStream cs = {8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    sceGxmShaderPatcherCreateVertexProgram(gxm.patcher, gxm.clear_vid, &ca, 1, &cs, 1, &gxm.clear_vprog);
    sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.clear_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, NULL, gxm.clear_vp_raw, &gxm.clear_fprog);
    gxm.clear_u_z = sceGxmProgramFindParameterByName(gxm.clear_vp_raw, "u_z");
    gxm.clear_u_col = sceGxmProgramFindParameterByName(gxm.clear_fp_raw, "u_col");

    gxm.blit_vp_raw = smbita_cg_compile_or_load(0, smbita_cg_hash_bytes(blit_vs, strlen(blit_vs)), blit_vs, gxm.report);
    gxm.blit_fp_raw = smbita_cg_compile_or_load(1, smbita_cg_hash_bytes(blit_fs, strlen(blit_fs)), blit_fs, gxm.report);
    sceGxmShaderPatcherRegisterProgram(gxm.patcher, gxm.blit_vp_raw, &gxm.blit_vid);
    sceGxmShaderPatcherRegisterProgram(gxm.patcher, gxm.blit_fp_raw, &gxm.blit_fid);
    const SceGxmProgramParameter *bp = sceGxmProgramFindParameterByName(gxm.blit_vp_raw, "a_pos");
    SceGxmVertexAttribute ba = {0, 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 2, (uint16_t)sceGxmProgramParameterGetResourceIndex(bp)};
    SceGxmVertexStream bs = {8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    sceGxmShaderPatcherCreateVertexProgram(gxm.patcher, gxm.blit_vid, &ba, 1, &bs, 1, &gxm.blit_vprog);
    sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.blit_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, NULL, gxm.blit_vp_raw, &gxm.blit_fprog);
    gxm.blit_u_uv = sceGxmProgramFindParameterByName(gxm.blit_vp_raw, "u_uv");

    static const float quad_verts[8] = { -1.0f, -1.0f,  1.0f, -1.0f,  1.0f, 1.0f,  -1.0f, 1.0f };
    gpu_alloc(&gxm.quad_ndc_vbo, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, 4096, 0);
    memcpy(gxm.quad_ndc_vbo.ptr, quad_verts, sizeof quad_verts);
    zgx_init_minimap_shader();
}

static uint32_t param_floats(const SceGxmProgramParameter *p, uint32_t max_floats) {
    if (!p) return 0;
    uint32_t n = sceGxmProgramParameterGetComponentCount(p) * sceGxmProgramParameterGetArraySize(p);
    return (n > max_floats) ? max_floats : n;
}

#include "gx_uniform_plan.inc"
#include "gx_shared_uniforms.inc"

void smbita_gxm_prof_snapshot(SmbitaRegionSnapshot *out) {
    *out=(SmbitaRegionSnapshot){
        .timers={g_smbita_prof_gxc_us,gxm.prof_draw_us,gxm.prof_flush_us,g_smbita_prof_tev_us,g_smbita_prof_dl_us},
        .counts={gxm.prof_static_hits,gxm.prof_dyn_hits,gxm.prof_static_vertices,gxm.prof_dynamic_vertices,
            gxm.prof_static_submits,gxm.prof_dynamic_submits,gxm.prof_static_submit_vertices,
            gxm.prof_dynamic_submit_vertices,uniform_fast_uploads,uniform_api_uploads}
    };
}

static VertEntry *get_vert_prog(const GxVertKey *key) {
    if((key->depth_clamp & SMBITA_VERTEX_SHARED) && !shared_vertex_enabled) {
        GxVertKey fallback=*key;fallback.depth_clamp&=~SMBITA_VERTEX_SHARED;
        return get_vert_prog(&fallback);
    }
    uint64_t h = smbita_cg_hash_bytes(key, sizeof *key);
    unsigned mask = VERT_CACHE_CAP - 1u;
    unsigned idx = (unsigned)h & mask;
    for (unsigned probe = 0; probe < VERT_CACHE_CAP; ++probe) {
        VertEntry *e = &gxm.vcache[(idx + probe) & mask];
        if (!e->used) {
            static char cg[16384];
            if (!smbita_cg_gen_vert(key, cg, sizeof cg)) return NULL;
            SceGxmProgram *prog = smbita_cg_compile_or_load_precise(0, h, cg, gxm.report);
            SharedUniforms shared={0};
            if((key->depth_clamp & SMBITA_VERTEX_SHARED) && (!prog || !shared_plan(prog,&shared,0))) {
                shared_dump_layout(prog);
                free(prog);shared_vertex_enabled=0;
                if(gxm.report) fputs("GXM shared vertex layout unavailable; checked default path retained\n",gxm.report);
                GxVertKey fallback=*key;fallback.depth_clamp&=~SMBITA_VERTEX_SHARED;
                return get_vert_prog(&fallback);
            }
            if (!prog) return NULL;
            SceGxmShaderPatcherId id = NULL;
            if (sceGxmShaderPatcherRegisterProgram(gxm.patcher, prog, &id) < 0) { free(prog); return NULL; }

            SceGxmVertexAttribute attrs[11];
            unsigned na = 0;
            static const struct { const char *name; uint16_t stream, off; uint8_t cnt; } spec[] = {
                {"a_pos", 0, 0, 3}, {"a_nrm", 0, 12, 3}, {"a_col", 0, 24, 4},
                {"a_tc0", 0, 40, 2}, {"a_tc1", 0, 48, 2}, {"a_tc2", 0, 56, 2},
                {"a_uvrect", 1, 0, 4},
                {"a_ptc0",0,12,3},{"a_ptc1",0,40,3},{"a_ptc2",0,52,3},
                {"a_platform",0,60,1}
            };
            for (unsigned i = 0; i < sizeof spec / sizeof *spec; ++i) {
                const SceGxmProgramParameter *p = sceGxmProgramFindParameterByName(prog, spec[i].name);
                if (!p) continue;
                attrs[na].streamIndex = spec[i].stream;
                attrs[na].offset = spec[i].off;
                attrs[na].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
                attrs[na].componentCount = spec[i].cnt;
                attrs[na].regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(p);
                ++na;
            }
            SceGxmVertexStream streams[2] = {
                {64, SCE_GXM_INDEX_SOURCE_INDEX_16BIT},
                {16, SCE_GXM_INDEX_SOURCE_INDEX_16BIT}
            };
            SceGxmVertexProgram *vp = NULL;
            int rc = sceGxmShaderPatcherCreateVertexProgram(gxm.patcher, id, attrs, na, streams, key->has_uvrect ? 2 : 1, &vp);
            if (rc < 0) { gxm_fail("CreateVertexProgram", rc); free(prog); return NULL; }

            e->used = 1; e->hash = h; e->key = *key; e->prog = prog; e->id = id; e->vprog = vp;
            for (unsigned i = 0; i < na; ++i) {
                if (attrs[i].streamIndex != 0) continue;
                unsigned end = attrs[i].offset + attrs[i].componentCount * sizeof(float);
                if (end > e->vertex_copy_bytes) e->vertex_copy_bytes = end;
            }
            e->shared=shared;
            if (smbita_load_prof_enabled) {
                /* Background metadata for rebuilding shader banks. No capture,
                 * synchronous file I/O or per-frame shader compilation. */
                char line[128];
                int length = snprintf(line, sizeof line, "GXM vertex_key=%016llx bytes=",
                                      (unsigned long long)h);
                const uint8_t *bytes = (const uint8_t *)key;
                for (unsigned i = 0; i < sizeof *key; ++i)
                    length += snprintf(line + length, sizeof line - (size_t)length, "%02x", bytes[i]);
                smbita_frame_log_submit(line, (size_t)length);
            }
            e->u_proj = sceGxmProgramFindParameterByName(prog, "u_proj");
            e->u_mv = sceGxmProgramFindParameterByName(prog, "u_mv");
            e->u_nrm = sceGxmProgramFindParameterByName(prog, "u_nrm");
            uint8_t tm_mask = 0, pm_mask = 0;
            for (int i = 0; i < 8; ++i) {
                char nm[16];
                snprintf(nm, sizeof nm, "u_texmtx%d", i); e->u_texmtx[i] = sceGxmProgramFindParameterByName(prog, nm);
                if (e->u_texmtx[i]) tm_mask |= (uint8_t)(1u << i);
                snprintf(nm, sizeof nm, "u_post%d", i); e->u_post[i] = sceGxmProgramFindParameterByName(prog, nm);
                if (e->u_post[i]) pm_mask |= (uint8_t)(1u << i);
            }
            e->texmtx_mask = tm_mask;
            e->post_mask = pm_mask;
            e->u_mat = sceGxmProgramFindParameterByName(prog, "u_mat");
            e->u_amb = sceGxmProgramFindParameterByName(prog, "u_amb");
            e->u_lpos = sceGxmProgramFindParameterByName(prog, "u_lpos");
            e->u_ldir = sceGxmProgramFindParameterByName(prog, "u_ldir");
            e->u_lcos = sceGxmProgramFindParameterByName(prog, "u_lcos");
            e->u_ldist = sceGxmProgramFindParameterByName(prog, "u_ldist");
            e->u_lcol = sceGxmProgramFindParameterByName(prog, "u_lcol");
            e->n_lpos = param_floats(e->u_lpos, 32u);
            e->n_ldir = param_floats(e->u_ldir, 32u);
            e->n_lcos = param_floats(e->u_lcos, 32u);
            e->n_ldist = param_floats(e->u_ldist, 32u);
            e->n_lcol = param_floats(e->u_lcol, 32u);
            vertex_uniform_plan(e);
            ++gxm.vcache_count; ++gxm.prof_vcomp;
            return e;
        }
        if (e->hash == h && memcmp(&e->key, key, sizeof *key) == 0) return e;
    }
    return NULL;
}

static FragEntry *get_frag_prog(const GxFragKey *key) {
    if(key->st[1].alpha_strategy && !shared_fragment_enabled) {
        GxFragKey fallback=*key;fallback.st[1].alpha_strategy=0;
        return get_frag_prog(&fallback);
    }
    /* Recurring materials share this path across the world and UI passes.
     * The selector is just a hint. Exact key equality owns every reuse. */
    unsigned bucket = (key->tev_n * 13u + key->fog_type * 7u + key->tex_valid +
                       key->ui_tev + key->st[0].cin[1] * 5u + key->st[0].alpha_strategy) & 63u;
    FragEntry **recent = gxm.recent_fragment[bucket];
    for (unsigned i = 0; i < 2; ++i) {
        if (recent[i] && recent[i]->used && !memcmp(&recent[i]->key, key, sizeof *key))
            return recent[i];
    }
    uint64_t h = smbita_cg_hash_bytes(key, sizeof *key);
    unsigned mask = FRAG_CACHE_CAP - 1u;
    unsigned idx = (unsigned)h & mask;
    for (unsigned probe = 0; probe < FRAG_CACHE_CAP; ++probe) {
        FragEntry *e = &gxm.fcache[(idx + probe) & mask];
        if (!e->used) {
            static char cg[24576];
            if (!smbita_cg_gen_frag(key, cg, sizeof cg)) return NULL;
            SceGxmProgram *prog = smbita_cg_compile_or_load(1, h, cg, gxm.report);
            SharedUniforms shared={0};
            if(key->st[1].alpha_strategy && (!prog || !shared_plan(prog,&shared,1))) {
                shared_dump_layout(prog);
                free(prog);shared_fragment_enabled=0;
                if(gxm.report) fputs("GXM shared fog layout unavailable; checked default path retained\n",gxm.report);
                GxFragKey fallback=*key;fallback.st[1].alpha_strategy=0;
                return get_frag_prog(&fallback);
            }
            if (!prog) return NULL;
            if (key->st[0].alpha_strategy) {
                char row[192];
                int n=snprintf(row,sizeof row,"GXM alpha_shader strategy=%u discard=%u key=%016llx",
                    key->st[0].alpha_strategy,sceGxmProgramIsDiscardUsed(prog),(unsigned long long)h);
                if(n>0 && n<(int)sizeof row) smbita_frame_log_submit(row,(size_t)n);
            }
            SceGxmShaderPatcherId id = NULL;
            if (sceGxmShaderPatcherRegisterProgram(gxm.patcher, prog, &id) < 0) { free(prog); return NULL; }
            e->used = 1; e->hash = h; e->key = *key; e->prog = prog; e->id = id;
            e->shared=shared;
            if (diagnostic.log) e->binary_hash = smbita_cg_hash_bytes(prog, sceGxmProgramGetSize(prog));
            e->u_tev_c0 = sceGxmProgramFindParameterByName(prog, "u_tev_c0");
            e->u_tev_c1 = sceGxmProgramFindParameterByName(prog, "u_tev_c1");
            e->u_acmp_ref = sceGxmProgramFindParameterByName(prog, "u_acmp_ref");
            e->u_efb_scale = sceGxmProgramFindParameterByName(prog, "u_efb_scale");
            e->u_reg = sceGxmProgramFindParameterByName(prog, "u_reg");
            e->u_konst = sceGxmProgramFindParameterByName(prog, "u_konst");
            e->u_imtx = sceGxmProgramFindParameterByName(prog, "u_imtx");
            e->n_reg = param_floats(e->u_reg, 16u);
            e->n_konst = param_floats(e->u_konst, 32u);
            e->n_imtx = param_floats(e->u_imtx, 24u);
            e->u_fog = sceGxmProgramFindParameterByName(prog, "u_fog");
            e->u_fog_color = sceGxmProgramFindParameterByName(prog, "u_fog_color");
            uint8_t tsmask = 0;
            for (int i = 0; i < 8; ++i) {
                char nm[16]; snprintf(nm, sizeof nm, "u_texsize%d", i);
                e->u_texsize[i] = sceGxmProgramFindParameterByName(prog, nm);
                if (e->u_texsize[i]) tsmask |= (uint8_t)(1u << i);
            }
            e->texsize_mask = tsmask;
            uint8_t tmask = 0;
            for (int i = 0; i < 8; ++i) {
                char nm[16]; snprintf(nm, sizeof nm, "u_tex%d", i);
                if (sceGxmProgramFindParameterByName(prog, nm)) tmask |= (uint8_t)(1u << i);
            }
            e->tex_mask = tmask;
            e->has_unifs = (uint8_t)(e->u_tev_c0 || e->u_tev_c1 || e->u_acmp_ref || e->u_efb_scale ||
                                     e->u_reg || e->u_konst || e->u_imtx || e->u_fog || e->u_fog_color ||
                                     tsmask != 0);
            fragment_uniform_plan(e);
            e->has_unifs=e->uniforms.count!=0;
            if(smbita_load_prof_enabled) {
                /* Observed configuration metadata lets future source changes
                 * warm the exact fragment variants before menus/gameplay. */
                char row[2*sizeof *key+64];
                int n=snprintf(row,sizeof row,"GXM fragment_key=%016llx bytes=",(unsigned long long)h);
                const uint8_t *bytes=(const uint8_t *)key;
                for(unsigned i=0;i<sizeof *key;++i)
                    n+=snprintf(row+n,sizeof row-(size_t)n,"%02x",bytes[i]);
                smbita_frame_log_submit(row,(size_t)n);
            }
            e->n_blends = 0;
            ++gxm.fcache_count; ++gxm.prof_fcomp;
            recent[1] = recent[0];
            recent[0] = e;
            return e;
        }
        if (e->hash == h && memcmp(&e->key, key, sizeof *key) == 0) {
            recent[1] = recent[0];
            recent[0] = e;
            return e;
        }
    }
    return NULL;
}

static SceGxmFragmentProgram *get_blended_frag_state(FragEntry *fe, const VertEntry *ve, uint32_t bk,
                                                     const SceGxmBlendInfo *blend) {
    for (unsigned i = 0; i < fe->n_blends; ++i) {
        if (fe->blends[i].blend_key == bk && fe->blends[i].ve == ve) return fe->blends[i].fprog;
    }
    SceGxmFragmentProgram *fp = NULL;
    const SceGxmBlendInfo *bi = bk == 0 ? NULL : blend;
    SceGxmBlendInfo masked_blend;
    if (bk & BLEND_KEY_NO_COLOR_WRITES) {
        masked_blend = *blend;
        masked_blend.colorMask = SCE_GXM_COLOR_MASK_NONE;
        bi = &masked_blend;
    }
    int rc = sceGxmShaderPatcherCreateFragmentProgram(
        gxm.patcher, fe->id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, bi, ve->prog, &fp);
    if (rc < 0) { gxm_fail("CreateFragmentProgram", rc); return NULL; }
    if (fe->n_blends < BLEND_VARIANTS_CAP) {
        fe->blends[fe->n_blends].blend_key = bk;
        fe->blends[fe->n_blends].ve = ve;
        fe->blends[fe->n_blends].fprog = fp;
        ++fe->n_blends;
    }
    return fp;
}

static SceGxmFragmentProgram *get_blended_frag(FragEntry *fe, const VertEntry *ve, uint32_t bk) {
    return get_blended_frag_state(fe, ve, bk, &gxm.blend_info);
}

/* ---- GxGpu interface ---- */
static void gxm_shutdown(void);

__attribute__((no_profile_instrument_function)) static bool gxm_init(int width, int height, bool vsync, int msaa) {
    if (width != (int)FB_W || height != (int)FB_H || msaa) { gxm_fail("resolution/msaa", -1); return false; }
    native_packets_enabled = 0;
    dev_stage_barrier = 0;
    if (gxm.ready) return true;
    memset(&background, 0, sizeof background);
    background.width = BG_DEFAULT_W;
    background.height = BG_DEFAULT_H;
    FILE *background_flag = fopen(SMBITA_DATA_DIR "/bg_resolution.txt", "r");
    if (background_flag) {
        unsigned w = 0, h = 0;
        if (fscanf(background_flag, "%u %u", &w, &h) == 2 && w == BG_DEFAULT_W && h == BG_DEFAULT_H)
            background.requested = 1;
        fclose(background_flag);
    }
    FILE *scene_flag = smbita_open_setting("scene_resolution.txt");
    if (scene_flag) {
        char profile[24] = {0};
        unsigned w = 0, h = 0;
        if (fgets(profile, sizeof profile, scene_flag) &&
            sscanf(profile, "%u %u", &w, &h) == 2 &&
                ((w == BG_DEFAULT_W && h == BG_DEFAULT_H) || (w == 640u && h == 368u) ||
                 (w == 544u && h == 312u))) {
            background.requested = background.whole_scene = 1;
            background.width = w;
            background.height = h;
        } else if (!strcmp(profile, "auto\n") || !strcmp(profile, "auto\r\n") || !strcmp(profile, "auto")) {
            background.requested = background.whole_scene = background.automatic = 1;
        }
        fclose(scene_flag);
    } else if (!background.requested) {
        background.requested = background.whole_scene = background.automatic = 1;
    }
    background.stride = (background.width + 63u) & ~63u;
    FILE *log = gxm.report ? gxm.report : stderr;
    diagnostic_begin(log);
    FILE *native_scene = fopen(SMBITA_DATA_DIR "/native_scene.txt","r");
    smbita_fidelity_scene_enabled = native_scene && fgetc(native_scene)=='1';
    if (native_scene) fclose(native_scene);
    FILE *gear_flag = fopen(SMBITA_DATA_DIR "/gear_packets.txt", "r");
    FILE *material_flag = fopen(SMBITA_DATA_DIR "/prepared_gma_stage.txt", "r");
    smbita_prepared_gma_stage = 0;
    if (material_flag) {
        int stage;
        if (fscanf(material_flag, "%d", &stage) == 1 && stage > 0 && stage <= 999)
            smbita_prepared_gma_stage = stage;
        fclose(material_flag);
    }
    if (gear_flag) {
        int mode = fgetc(gear_flag);
        smbita_gear_packet_mode = mode >= '1' && mode <= '3' ? mode-'0' : 0;
        fclose(gear_flag);
    }
    FILE *rigid_flag = fopen(SMBITA_DATA_DIR "/rigid_audit.txt", "r");
    rigid_audit_requested = rigid_flag != NULL;
    if (rigid_flag) fclose(rigid_flag);
    whale_capture_skip = smbita_core0_feature(8u) ? 3u : 0u;
    smbita_world_benchmark_stage = 0;
    smbita_backdrop_benchmark_stage = 0;
    FILE *benchmark = fopen(SMBITA_DATA_DIR "/world_benchmark.txt", "r");
    if (benchmark) {
        unsigned stage;
        char pass[16];
        int fields = fscanf(benchmark, "%u%15s", &stage, pass);
        if (fields == 2 && stage > 0 && stage <= 999 && !strcmp(pass, "backdrop")) {
            smbita_backdrop_benchmark_stage = stage;
            fprintf(log, "GXM backdrop benchmark stage=%u\n", stage);
        } else if (fields == 1 && (stage == 27 || stage == 228)) {
            smbita_world_benchmark_stage = stage;
            fprintf(log, "GXM world_benchmark stage=%u\n", stage);
        }
        fclose(benchmark);
    }
    smbita_backdrop_detail_pixels = 10;
    FILE *detail = fopen(SMBITA_DATA_DIR "/backdrop_detail.txt", "r");
    if (detail) {
        unsigned pixels;
        if (fscanf(detail, "%u", &pixels) == 1 && pixels >= 10 && pixels <= 32)
            smbita_backdrop_detail_pixels = pixels;
        fclose(detail);
    }
    FILE *ui_eye = fopen(SMBITA_DATA_DIR "/ui_eye_space.txt", "r");
    smbita_ui_eye_space_enabled = ui_eye && fgetc(ui_eye) == '1';
    if (ui_eye) fclose(ui_eye);
    FILE *map_geometry = fopen(SMBITA_DATA_DIR "/native_minimap.txt", "r");
    smbita_native_minimap_enabled = map_geometry && fgetc(map_geometry) == '1';
    if (map_geometry) fclose(map_geometry);
    smbita_terrain_minimap_stage = 0;
    smbita_scene_quality = 0;
    memset(smbita_scene_quality_stages, 0, sizeof smbita_scene_quality_stages);
    material_shader_unavailable = 0;
    FILE *quality = fopen(SMBITA_DATA_DIR "/scene_quality.txt", "r");
    if (quality) {
        char line[64];
        while (fgets(line, sizeof line, quality)) {
            unsigned mask, stage;
            int fields = sscanf(line, "%u %u", &mask, &stage);
            if (fields == 1 && mask <= SMBITA_SCENE_QUALITY_MAX) smbita_scene_quality = mask;
            if (fields == 2 && mask <= SMBITA_SCENE_QUALITY_MAX && stage > 0 &&
                stage < sizeof smbita_scene_quality_stages / sizeof *smbita_scene_quality_stages)
                smbita_scene_quality_stages[stage] = (uint16_t)(mask + 1u);
        }
        fclose(quality);
    }
    FILE *map_terrain = fopen(SMBITA_DATA_DIR "/terrain_minimap.txt", "r");
    if (map_terrain) {
        unsigned stage;
        if (fscanf(map_terrain, "%u", &stage) == 1 && (stage == 27 || stage == 228))
            smbita_terrain_minimap_stage = stage;
        fclose(map_terrain);
    }
    smbita_world_atlas_stage = 0;
    smbita_world_atlas_all = 0;
    FILE *world_atlas = fopen(SMBITA_DATA_DIR "/world_atlas.txt", "r");
    if (world_atlas) {
        char mode[16];
        if (fscanf(world_atlas, "%15s", mode) == 1) {
            char *end;
            unsigned long stage = strtoul(mode, &end, 10);
            if (!*end && stage >= 1 && stage <= 999) smbita_world_atlas_stage = (unsigned)stage;
            smbita_world_atlas_all = strcmp(mode, "all") == 0;
        }
        fclose(world_atlas);
    }
    if (smbita_town_select) {
        FILE *flag=fopen(SMBITA_DATA_DIR "/town_visibility.txt","r");
        smbita_town_select(flag && fgetc(flag)=='1');
        if (flag) fclose(flag);
    }
    if (smbita_world_select) {
        FILE *flag = fopen(SMBITA_DATA_DIR "/native_world.txt", "r");
        unsigned stage = 0;
        int all = 0;
        if (flag) {
            char mode[16];
            if (fscanf(flag, "%15s", mode) == 1) {
                char *end;
                unsigned long id = strtoul(mode, &end, 10);
                if (!*end && id <= 999) stage = (unsigned)id;
                all = strcmp(mode, "all") == 0;
            }
            fclose(flag);
        }
        smbita_world_select(stage, all);
    }
    FILE *whale_flag = fopen(SMBITA_DATA_DIR "/whale_capture_skip.txt", "r");
    if (whale_flag) {
        unsigned mask;
        if (fscanf(whale_flag, "%u", &mask) == 1 && mask <= 3)
            whale_capture_skip = mask;
        fclose(whale_flag);
    }
    memset(&stage_probe, 0, sizeof stage_probe);
    FILE *probe_flag = fopen(SMBITA_DATA_DIR "/gpu_stage1.txt", "r");
    if (probe_flag) {
        char mode[20] = {0};
        if (fscanf(probe_flag, "%19s", mode) == 1) {
            stage_probe.menu = strcmp(mode, "safe-alpha-menu") == 0;
            stage_probe.live = strcmp(mode, "safe-alpha-live") == 0;
        }
        if (stage_probe.live)
            stage_probe.passes = alpha_live_passes;
        else if (stage_probe.menu || strcmp(mode, "safe-alpha") == 0)
            stage_probe.passes = alpha_passes;
        else
            stage_probe.passes = stage_passes;
        stage_probe.enabled = 1;
        fclose(probe_flag);
        if (stage_probe.live) {
            fputs("GXM continuous Stage 1/menu alpha telemetry enabled\n", log);
        } else {
            fprintf(log, "GXM %s workload comparison enabled (%s)\n", stage_probe.menu ? "menu" : "Stage 1",
                    stage_probe.passes == alpha_passes ? "safe-alpha" : "diagnostic");
        }
    }
    fputs("GXM exact safe alpha/blend policy: all Main Game 3D phases and selection; cutouts retained\n",log);
    fprintf(log, "SMBITA native sceGxm + vitaShaRK init (%ux%u, stride=%u)\n", FB_W, FB_H, FB_STRIDE); fflush(log);

    SceGxmInitializeParams ip;
    memset(&ip, 0, sizeof ip);
    ip.flags = 0;
    ip.displayQueueMaxPendingCount = FB_COUNT - 1u;
    ip.displayQueueCallback = display_cb;
    ip.displayQueueCallbackDataSize = sizeof(DisplayCbData);
    FILE *larger_buffer = fopen(SMBITA_DATA_DIR "/gxm_param16.txt", "r");
    ip.parameterBufferSize = larger_buffer ? SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE : 4u * 1024u * 1024u;
    if (larger_buffer) fclose(larger_buffer);
    gxm.parameter_mib = ip.parameterBufferSize / (1024u * 1024u);
    int rc = sceGxmInitialize(&ip);
    if (rc < 0) { gxm_fail("sceGxmInitialize", rc); return false; }
    atomic_store(&display_callback_frame, gxm.prof_frames);
    atomic_store(&display_set_errors, 0);
    memset(gxm.ring_frame, 0, sizeof gxm.ring_frame);
    gxm.ring_slot = gxm.prof_frames % DYN_RING_SLOTS;
    gxm.dyn_vert_pos = 0;
    gxm.pend_active = 0;
    gxm.frame_open = 0;
    gxm.fragment_notify = sceGxmGetNotificationRegion();
    if (gxm.fragment_notify)
        for (unsigned i = 0; i < DYN_RING_SLOTS; ++i) gxm.fragment_notify[i] = 0;
    fprintf(log, "GXM parameter buffer %u MiB; fragment notification %s\n",
            gxm.parameter_mib, gxm.fragment_notify ? "available" : "unavailable");

    if (!gpu_alloc(&gxm.vdm_ring, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 512u * 1024u, 0) ||
        !gpu_alloc(&gxm.vtx_ring, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4u * 1024u * 1024u, 0) ||
        !gpu_alloc(&gxm.frag_ring, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 2u * 1024u * 1024u, 0) ||
        !gpu_alloc(&gxm.usse_ring, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 2u * 1024u * 1024u, 2)) {
        gxm_shutdown(); return false;
    }

    gxm.ctx_host_mem = malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    SceGxmContextParams cp;
    memset(&cp, 0, sizeof cp);
    cp.hostMem = gxm.ctx_host_mem;
    cp.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    cp.vdmRingBufferMem = gxm.vdm_ring.ptr;
    cp.vdmRingBufferMemSize = gxm.vdm_ring.size;
    cp.vertexRingBufferMem = gxm.vtx_ring.ptr;
    cp.vertexRingBufferMemSize = gxm.vtx_ring.size;
    cp.fragmentRingBufferMem = gxm.frag_ring.ptr;
    cp.fragmentRingBufferMemSize = gxm.frag_ring.size;
    cp.fragmentUsseRingBufferMem = gxm.usse_ring.ptr;
    cp.fragmentUsseRingBufferMemSize = gxm.usse_ring.size;
    cp.fragmentUsseRingBufferOffset = gxm.usse_ring.usse_offset;
    rc = sceGxmCreateContext(&cp, &gxm.ctx);
    if (rc < 0) { gxm_fail("sceGxmCreateContext", rc); gxm_shutdown(); return false; }

    SceGxmRenderTargetParams rtp;
    memset(&rtp, 0, sizeof rtp);
    rtp.flags = 0; rtp.width = FB_W; rtp.height = FB_H;
    rtp.scenesPerFrame = background.requested && !background.whole_scene ? 2 : 1;
    rtp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE; rtp.multisampleLocations = 0;
    rtp.driverMemBlock = -1;
    rc = sceGxmCreateRenderTarget(&rtp, &gxm.rt);
    if (rc < 0) { gxm_fail("sceGxmCreateRenderTarget", rc); gxm_shutdown(); return false; }

    for (unsigned i = 0; i < FB_COUNT; ++i) {
        if (!gpu_alloc(&gxm.fb_mem[i], SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, FB_STRIDE * FB_H * 4u, 0)) {
            gxm_shutdown(); return false;
        }
        memset(gxm.fb_mem[i].ptr, 0, FB_STRIDE * FB_H * 4u);
        rc = sceGxmColorSurfaceInit(&gxm.fb_surf[i], SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
            SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
            SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, FB_W, FB_H, FB_STRIDE, gxm.fb_mem[i].ptr);
        if (rc < 0) { gxm_fail("ColorSurfaceInit", rc); gxm_shutdown(); return false; }
        rc = sceGxmSyncObjectCreate(&gxm.fb_sync[i]);
        if (rc < 0) { gxm_fail("SyncObjectCreate", rc); gxm_shutdown(); return false; }
    }

    unsigned dw = (FB_W + 31u) & ~31u, dh = (FB_H + 31u) & ~31u;
    if (!gpu_alloc(&gxm.depth_mem, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, dw * dh * 4u, 0)) {
        gxm_shutdown(); return false;
    }
    rc = sceGxmDepthStencilSurfaceInit(&gxm.depth_surf, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
        SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, dw, gxm.depth_mem.ptr, NULL);
    if (rc < 0) { gxm_fail("DepthStencilSurfaceInit", rc); gxm_shutdown(); return false; }

    if (!gpu_alloc(&gxm.patch_buf, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4u * 1024u * 1024u, 0) ||
        !gpu_alloc(&gxm.patch_vusse, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 2u * 1024u * 1024u, 1) ||
        !gpu_alloc(&gxm.patch_fusse, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 2u * 1024u * 1024u, 2)) {
        gxm_shutdown(); return false;
    }
    SceGxmShaderPatcherParams spp;
    memset(&spp, 0, sizeof spp);
    spp.hostAllocCallback = patch_host_alloc; spp.hostFreeCallback = patch_host_free;
    spp.bufferAllocCallback = patch_buf_alloc; spp.bufferFreeCallback = patch_buf_free;
    spp.vertexUsseAllocCallback = patch_vusse_alloc; spp.vertexUsseFreeCallback = patch_vusse_free;
    spp.fragmentUsseAllocCallback = patch_fusse_alloc; spp.fragmentUsseFreeCallback = patch_fusse_free;
    rc = sceGxmShaderPatcherCreate(&spp, &gxm.patcher);
    if (rc < 0) { gxm_fail("ShaderPatcherCreate", rc); gxm_shutdown(); return false; }

    if (shark_init("ur0:data/libshacccg.suprx") < 0) {
        gxm_fail("shark_init", -1); gxm_shutdown(); return false;
    }
    shark_set_warnings_level(SHARK_WARN_SILENT);

    if (!gpu_alloc(&gxm.dyn_vbo, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, DYN_RING_SLOTS * DYN_VERTS_PER_SLOT * 64u, 0) ||
        !gpu_alloc(&gxm.dyn_rect, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, DYN_RING_SLOTS * DYN_VERTS_PER_SLOT * 16u, 0) ||
        !gpu_alloc(&gxm.idx_linear, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, GXM_INDEX_VERTICES * 2u, 0) ||
        !gpu_alloc(&gxm.idx_quad, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, GXM_INDEX_VERTICES / 4u * 6u * 2u, 0) ||
        !gpu_alloc(&gxm.tex_heap, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, TEX_HEAP_BYTES, 0)) {
        gxm_shutdown(); return false;
    }
    FILE *geometry_flag = fopen(SMBITA_DATA_DIR "/vbo_cdram.txt", "r");
    int prefer_cdram = geometry_flag != NULL;
    if (geometry_flag) fclose(geometry_flag);
    SceKernelMemBlockType geometry_type = prefer_cdram ?
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
    int geometry_allocated = gpu_alloc(&gxm.static_vbo, geometry_type, STATIC_VBO_BYTES, 0);
    if (!geometry_allocated && prefer_cdram) {
        fputs("GXM static geometry CDRAM unavailable; falling back to uncached main RAM\n", log);
        geometry_type = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
        geometry_allocated = gpu_alloc(&gxm.static_vbo, geometry_type, STATIC_VBO_BYTES, 0);
    }
    if (!geometry_allocated) { gxm_shutdown(); return false; }
    fprintf(log, "GXM static geometry buffer 12 MiB in %s\n",
            geometry_type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW ? "CDRAM" : "uncached main RAM");
    shared_init(log);
    uint16_t *lin = (uint16_t *)gxm.idx_linear.ptr;
    for (unsigned i = 0; i < GXM_INDEX_VERTICES; ++i) lin[i] = (uint16_t)i;
    uint16_t *qd = (uint16_t *)gxm.idx_quad.ptr;
    for (unsigned q = 0; q < GXM_INDEX_VERTICES / 4u; ++q) {
        uint16_t b = (uint16_t)(q * 4u);
        qd[q * 6 + 0] = b; qd[q * 6 + 1] = b + 1; qd[q * 6 + 2] = b + 2;
        qd[q * 6 + 3] = b; qd[q * 6 + 4] = b + 2; qd[q * 6 + 5] = b + 3;
    }
    gxm.tex_blocks = calloc(1, sizeof(TexBlock));
    gxm.tex_blocks->offset = 0; gxm.tex_blocks->size = gxm.tex_heap.size; gxm.tex_blocks->used = 0;
    if (smbita_present_shader_loading)
        fprintf(log, "GXM shader loading screen result=%d\n", smbita_present_shader_loading(gxm.fb_mem[FB_COUNT - 1u].ptr, FB_STRIDE));
    init_builtin_shaders();
    background_init_without_showing_test(log);
    /* Preserve the warmup image until the splash takes over scanout. */
    for (unsigned i = 0; i + 1u < FB_COUNT; ++i)
        memset(gxm.fb_mem[i].ptr, 0, FB_STRIDE * FB_H * 4u);

    gxm.vp_x = 0; gxm.vp_y = 0; gxm.vp_w = (int)FB_W; gxm.vp_h = (int)FB_H;
    gxm.sc_on = 0; gxm.cull_mode = GX_CULL_BACK;
    gxm.depth_cmp = 1; gxm.depth_func = GX_LEQUAL; gxm.depth_upd = 1;
    gxm.blend_type = GX_BM_NONE; gxm.blend_key = 0;
    gxm.vsync = vsync ? 1 : 0;
    gxm.fb_front = FB_COUNT - 1u; gxm.fb_back = 0;
    gxm.static_vbo_pos = 0;
    gxm.static_vbo_full = 0;
    ++gxm.static_vbo_generation;
    memset(gxm.static_bounds, 0, sizeof gxm.static_bounds);
    gxm.has_bounds_matrix = 0;
    gxm.ready = 1;
    smbita_frame_log_start(log);
    if (smbita_world_atlas_stage && smbita_world_atlas_prefetch)
        smbita_world_atlas_prefetch(smbita_world_atlas_stage);
    if (smbita_world_atlas_stage || smbita_world_atlas_all) {
        uint64_t began = sceKernelGetSystemTimeWide();
        unsigned prepared = 0;
        for (unsigned wrap = 0; wrap < 2; ++wrap) {
            for (unsigned fog = 0; fog < 2; ++fog) {
                GxDrawConsts dc = {0};
                const GxDrawCall draw = {.dc = &dc};
                dc.mode[2] = 1;
                dc.acmp[0] = dc.acmp[1] = 7;
                dc.tg2[3] = wrap ? SMBITA_DRAW_ATLAS_ADDRESSING : 0;
                dc.fog[0] = fog ? 2.0f : 0.0f;
                GxVertKey vert;
                GxFragKey frag;
                uint8_t coords = smbita_cg_make_frag_key(&draw, &frag);
                smbita_cg_make_vert_key(&draw, coords, &vert);
                VertEntry *ve = get_vert_prog(&vert);
                FragEntry *fe = get_frag_prog(&frag);
                prepared += ve && fe && get_blended_frag(fe, ve, 0);
            }
        }
        fprintf(log, "GXM stage atlas warmup: %u/4, %.3f ms\n",
                prepared, (double)(sceKernelGetSystemTimeWide() - began) / 1000.0);
    }
    /* Compile known position/lighting variants before menu/gameplay audio.
     * Unseen fragment/material variants still use the ordinary cache path. */
    {
#include "gx_vertex_prewarm.inc"
        uint64_t started=sceKernelGetSystemTimeWide();unsigned warmed=0;
        for(unsigned i=0;i<sizeof startup_vertex_keys/sizeof startup_vertex_keys[0];++i) {
            GxVertKey key;memcpy(&key,startup_vertex_keys[i],sizeof key);
            for(unsigned clamp=0;clamp<2;++clamp) {
                key.depth_clamp=SMBITA_VERTEX_CLIP_VERSION|clamp;
                warmed+=get_vert_prog(&key)!=NULL;
            }
        }
        fprintf(log,"GXM startup vertex warmup: %u/%u variants, %.3f ms; shared vertex=%d\n",
            warmed,(unsigned)(2*sizeof startup_vertex_keys/sizeof startup_vertex_keys[0]),
            (double)(sceKernelGetSystemTimeWide()-started)/1000.0,shared_vertex_enabled);
        {
            started=sceKernelGetSystemTimeWide();unsigned ready=0;
            for(unsigned fog=0;fog<2;++fog)for(unsigned clamp=0;clamp<2;++clamp) {
                GxVertKey key={0};key.gx_mode=1;key.chan_flags=12;key.tc_mask=3;
                key.tc_proj_mask=3;key.fog_on=fog;
                key.depth_clamp=SMBITA_VERTEX_CLIP_VERSION|SMBITA_VERTEX_PARTICLE|clamp;
                ready+=get_vert_prog(&key)!=NULL;
            }
            fprintf(log,"GXM confetti vertex warmup: %u/4 variants, %.3f ms; original projected specular coordinates\n",
                ready,(double)(sceKernelGetSystemTimeWide()-started)/1000.0);
            particle_enabled=ready==4;
            if(!particle_enabled)fputs("GXM confetti batch shaders unavailable; original drawing retained\n",log);
        }
        {
#include "gx_fragment_prewarm.inc"
            started=sceKernelGetSystemTimeWide();warmed=0;
            for(unsigned i=0;i<startup_fragment_count;++i) {
                GxFragKey key;memcpy(&key,startup_fragment_keys[i],sizeof key);
                warmed+=get_frag_prog(&key)!=NULL;
            }
            fprintf(log,"GXM startup fragment warmup: %u/%u variants, %.3f ms; before game/audio\n",
                warmed,startup_fragment_count,(double)(sceKernelGetSystemTimeWide()-started)/1000.0);
        }
        gxm.prof_vcomp=gxm.prof_fcomp=0;
    }
    fprintf(log, "SMBITA native sceGxm ready!\n"); fflush(log);
    return true;
}

static SceGxmTextureAddrMode gxm_wrap(int mode) {
    return mode == GX_REPEAT ? SCE_GXM_TEXTURE_ADDR_REPEAT :
           mode == GX_MIRROR ? SCE_GXM_TEXTURE_ADDR_MIRROR : SCE_GXM_TEXTURE_ADDR_CLAMP;
}

static uint32_t morton_axis(uint32_t coordinate, uint32_t mask, unsigned tile_shift, unsigned axis) {
    /* SGX543 stores Y in bit 0, X in bit 1, and tiles along the long axis. */
    uint32_t bits = coordinate & mask;
    bits = (bits | (bits << 8)) & 0x00FF00FFu;
    bits = (bits | (bits << 4)) & 0x0F0F0F0Fu;
    bits = (bits | (bits << 2)) & 0x33333333u;
    bits = (bits | (bits << 1)) & 0x55555555u;
    return ((coordinate & ~mask) << tile_shift) | (bits << axis);
}

static void *gxm_tex_create_impl(const uint32_t *rgba, int w, int h, int ws, int wt, int mipmap) {
    if (!gxm.ready || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096) return NULL;
    /* Downscale large mipmapped 3D textures 2x (keep 2D UI/fonts full-res). */
    uint32_t *down = NULL;
    if (mipmap && w >= 256 && h >= 256 && (w & 1) == 0 && (h & 1) == 0) {
        int nw = w >> 1, nh = h >> 1;
        down = malloc((size_t)nw * (size_t)nh * 4u);
        if (down) {
            for (int y = 0; y < nh; ++y) {
                const uint32_t *r0 = rgba + (size_t)(y * 2) * (size_t)w;
                const uint32_t *r1 = r0 + w;
                uint32_t *dst = down + (size_t)y * (size_t)nw;
                for (int x = 0; x < nw; ++x) {
                    uint32_t p00 = r0[x * 2], p01 = r0[x * 2 + 1], p10 = r1[x * 2], p11 = r1[x * 2 + 1];
                    uint32_t rb = (((p00 & 0x00FF00FFu) + (p01 & 0x00FF00FFu) + (p10 & 0x00FF00FFu) + (p11 & 0x00FF00FFu) + 0x00020002u) >> 2) & 0x00FF00FFu;
                    uint32_t ga = ((((p00 >> 8) & 0x00FF00FFu) + ((p01 >> 8) & 0x00FF00FFu) + ((p10 >> 8) & 0x00FF00FFu) + ((p11 >> 8) & 0x00FF00FFu) + 0x00020002u) >> 2) & 0x00FF00FFu;
                    dst[x] = rb | (ga << 8);
                }
            }
            rgba = down; w = nw; h = nh;
        }
    }
    int is_pot = (w & (w - 1)) == 0 && (h & (h - 1)) == 0;
    int force_linear = diagnostic.mode == DIAG_LINEAR32;
    int force_rgba8 = force_linear || diagnostic.mode == DIAG_SWIZZLED32;
    int swizzle = is_pot && !force_linear;
    int stride = swizzle ? w : ((w + 15) & ~15);
    size_t npix = (size_t)w * (size_t)h;
    SmbitaTextureAlpha alpha=smbita_gx_texture_alpha(rgba,npix);
    int all_opaque = alpha.opaque, all_1bit = alpha.one_bit;
    if (force_rgba8) all_opaque = all_1bit = 0;
    SceGxmTextureFormat fmt = all_opaque ? SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB :
                              all_1bit ? SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ABGR :
                              SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
    size_t bpp = (all_opaque || all_1bit) ? 2u : 4u;
    size_t bytes = (size_t)stride * (size_t)h * bpp;
    unsigned mip_levels = 1;
    if (mipmap && all_opaque && is_pot && w >= 8 && h >= 8) {
        bytes = smbita_rgb565_mip_bytes((unsigned)w, (unsigned)h, &mip_levels);
        swizzle = 0;
    }
    size_t off = 0;
    void *data = tex_heap_alloc(bytes, &off);
    if (!data) { free(down); gxm_fail("tex_heap_alloc", -1); return NULL; }

    if (mip_levels > 1) {
        smbita_rgb565_mip_write(data, rgba, (unsigned)w, (unsigned)h);
    } else if (swizzle) {
        uint32_t short_side = w < h ? (uint32_t)w : (uint32_t)h;
        uint32_t mask = short_side - 1u;
        unsigned tile_shift = (unsigned)__builtin_ctz(short_side);
        uint32_t columns[4096];
        for (int x = 0; x < w; ++x) columns[x] = morton_axis((uint32_t)x, mask, tile_shift, 1);
        if (all_opaque) {
            uint16_t *dst = (uint16_t *)data;
            for (int y = 0; y < h; ++y) {
                const uint32_t *src = rgba + (size_t)y * (size_t)w;
                uint32_t row = morton_axis((uint32_t)y, mask, tile_shift, 0);
                for (int x = 0; x < w; ++x) {
                    uint32_t p = src[x];
                    dst[row | columns[x]] =
                        (uint16_t)((((p & 0xF8u) << 8)) | (((p >> 8) & 0xFCu) << 3) | (((p >> 16) & 0xF8u) >> 3));
                }
            }
        } else if (all_1bit) {
            uint16_t *dst = (uint16_t *)data;
            for (int y = 0; y < h; ++y) {
                const uint32_t *src = rgba + (size_t)y * (size_t)w;
                uint32_t row = morton_axis((uint32_t)y, mask, tile_shift, 0);
                for (int x = 0; x < w; ++x) {
                    uint32_t p = src[x];
                    dst[row | columns[x]] =
                        (uint16_t)(((p >> 31) << 15) | (((p >> 19) & 31u) << 10) | (((p >> 11) & 31u) << 5) | ((p >> 3) & 31u));
                }
            }
        } else {
            uint32_t *dst = (uint32_t *)data;
            for (int y = 0; y < h; ++y) {
                const uint32_t *src = rgba + (size_t)y * (size_t)w;
                uint32_t row = morton_axis((uint32_t)y, mask, tile_shift, 0);
                for (int x = 0; x < w; ++x) {
                    dst[row | columns[x]] = src[x];
                }
            }
        }
    } else if (all_opaque) {
        for (int y = 0; y < h; ++y) {
            const uint32_t *src = rgba + (size_t)y * (size_t)w;
            uint16_t *dst = (uint16_t *)data + (size_t)y * (size_t)stride;
            for (int x = 0; x < w; ++x) {
                uint32_t p = src[x];
                dst[x] = (uint16_t)((((p & 0xF8u) << 8)) | (((p >> 8) & 0xFCu) << 3) | (((p >> 16) & 0xF8u) >> 3));
            }
        }
    } else if (all_1bit) {
        for (int y = 0; y < h; ++y) {
            const uint32_t *src = rgba + (size_t)y * (size_t)w;
            uint16_t *dst = (uint16_t *)data + (size_t)y * (size_t)stride;
            for (int x = 0; x < w; ++x) {
                uint32_t p = src[x];
                dst[x] = (uint16_t)(((p >> 31) << 15) | (((p >> 19) & 31u) << 10) | (((p >> 11) & 31u) << 5) | ((p >> 3) & 31u));
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            memcpy((uint32_t *)data + (size_t)y * (size_t)stride, rgba + (size_t)y * (size_t)w, (size_t)w * 4u);
        }
    }
    free(down);

    GxmTexture *t = calloc(1, sizeof *t);
    if (!t) { tex_heap_free_now(data); return NULL; }
    int rc = mip_levels > 1
        ? sceGxmTextureInitLinear(&t->gxm_tex, data, fmt, (uint32_t)w, (uint32_t)h, mip_levels)
        : swizzle
        ? sceGxmTextureInitSwizzled(&t->gxm_tex, data, fmt, (uint32_t)w, (uint32_t)h, 0)
        : sceGxmTextureInitLinearStrided(&t->gxm_tex, data, fmt, (uint32_t)w, (uint32_t)h, (uint32_t)(stride * (int)bpp));
    if (rc < 0) { free(t); tex_heap_free_now(data); gxm_fail("TextureInit", rc); return NULL; }
    sceGxmTextureSetUAddrMode(&t->gxm_tex, swizzle || mip_levels > 1 ? gxm_wrap(ws) : SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&t->gxm_tex, swizzle || mip_levels > 1 ? gxm_wrap(wt) : SCE_GXM_TEXTURE_ADDR_CLAMP);
    if (swizzle || mip_levels > 1)
        sceGxmTextureSetMinFilter(&t->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&t->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    if (mip_levels > 1)
        sceGxmTextureSetMipFilter(&t->gxm_tex, SCE_GXM_TEXTURE_MIP_FILTER_ENABLED);
    t->data = data; t->offset = off; t->bytes = bytes; t->w = w; t->h = h; t->mips = (int)mip_levels; t->is_swizzled = swizzle; t->fmt = fmt;
    t->min_alpha = alpha.min_alpha;
    t->revision=1;
    t->next = gxm.textures; gxm.textures = t; gxm.tex_bytes += bytes;
    return t;
}

static void *gxm_tex_create_prepared(const SmbitaPreparedTexture *p, const void *pixels, int ws, int wt) {
    uint64_t started=smbita_load_prof_start();size_t off=0;
    void *data=tex_heap_alloc(p->data_bytes,&off);if(!data)return NULL;
    memcpy(data,pixels,p->data_bytes);
    GxmTexture *t=calloc(1,sizeof *t);if(!t){tex_heap_free_now(data);return NULL;}
    SceGxmTextureFormat format=p->format==0?SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB:
        p->format==1?SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ABGR:SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
    int rc=p->mips>1?sceGxmTextureInitLinear(&t->gxm_tex,data,format,p->out_width,p->out_height,p->mips):
        p->swizzled?sceGxmTextureInitSwizzled(&t->gxm_tex,data,format,p->out_width,p->out_height,0):
        sceGxmTextureInitLinearStrided(&t->gxm_tex,data,format,p->out_width,p->out_height,p->stride*(p->format==2?4:2));
    if(rc<0){free(t);tex_heap_free_now(data);return NULL;}
    sceGxmTextureSetUAddrMode(&t->gxm_tex,p->swizzled || p->mips>1?gxm_wrap(ws):SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&t->gxm_tex,p->swizzled || p->mips>1?gxm_wrap(wt):SCE_GXM_TEXTURE_ADDR_CLAMP);
    if (p->swizzled || p->mips > 1)
        sceGxmTextureSetMinFilter(&t->gxm_tex,SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&t->gxm_tex,SCE_GXM_TEXTURE_FILTER_LINEAR);
    if (p->mips > 1)
        sceGxmTextureSetMipFilter(&t->gxm_tex,SCE_GXM_TEXTURE_MIP_FILTER_ENABLED);
    t->data=data;t->offset=off;t->bytes=p->data_bytes;t->w=p->out_width;t->h=p->out_height;
    t->mips=p->mips;t->is_swizzled=p->swizzled;t->fmt=format;t->min_alpha=p->min_alpha;t->revision=1;
    t->next=gxm.textures;gxm.textures=t;gxm.tex_bytes+=p->data_bytes;
    smbita_load_prof_end(LOAD_TEXTURE,started);return t;
}

void *smbita_gxm_prepared_texture(const void *raw,unsigned w,unsigned h,unsigned fmt,int ws,int wt,int mipmap) {
    if(!gxm.ready || diagnostic.mode==DIAG_LINEAR32 || diagnostic.mode==DIAG_SWIZZLED32) return NULL;
    const SmbitaPreparedTexture *p=smbita_texture_cache_find(raw,w,h,fmt,mipmap);
    return p ? gxm_tex_create_prepared(p, smbita_texture_cache_data(p), ws, wt) : NULL;
}

static void *gxm_tex_create(const uint32_t *rgba, int w, int h, int ws, int wt, int mipmap) {
    uint64_t started = smbita_load_prof_start();
    void *handle = gxm_tex_create_impl(rgba, w, h, ws, wt, mipmap);
    smbita_load_prof_end(LOAD_TEXTURE, started);
    return handle;
}

static void gxm_tex_destroy(void *handle) {
    if (gear_scope) gear_drain();
    GxmTexture *t = (GxmTexture *)handle;
    if (!t) return;
    flush_batch();
    GxmTexture **p = &gxm.textures;
    while (*p && *p != t) p = &(*p)->next;
    if (!*p) {
        if (t->rt_async_handle && !t->data) free(t);
        return;
    }
    for (unsigned i = 0; i < 8; ++i) if (gxm.bound[i] == t) gxm.bound[i] = NULL;
    invalidate_bound_tex(t);
    smbita_gxm_zgx_invalidate();
    *p = t->next;
    gxm.tex_bytes -= t->bytes;
    if (t->rt) { sceGxmFinish(gxm.ctx); sceGxmDestroyRenderTarget(t->rt); }
    tex_heap_defer_free(t->data);
    free(t);
}

static void gxm_tex_image(void **handle, const uint32_t *rgba, int w, int h) {
    if (gear_scope) gear_drain();
    GxmTexture *t = (GxmTexture *)*handle;
    if (!t) { *handle = gxm_tex_create(rgba, w, h, GX_CLAMP, GX_CLAMP, 0); return; }
    if (!t->data) return;
    flush_batch();
    uint64_t started = smbita_load_prof_start();
    int stride = (w + 15) & ~15;
    size_t bytes = (size_t)stride * (size_t)h * 4u;
    size_t off = 0;
    void *data = tex_heap_alloc(bytes, &off);
    if (!data) { smbita_load_prof_end(LOAD_TEXTURE, started); return; }
    for (int y = 0; y < h; ++y)
        memcpy((uint32_t *)data + (size_t)y * (size_t)stride, rgba + (size_t)y * (size_t)w, (size_t)w * 4u);
    tex_heap_defer_free(t->data);
    gxm.tex_bytes -= t->bytes;
    t->data = data; t->offset = off; t->bytes = bytes; t->w = w; t->h = h; t->mips = 1; t->is_swizzled = 0; t->fmt = SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
    t->min_alpha = smbita_gx_texture_alpha(rgba,(size_t)w*(size_t)h).min_alpha;
    ++t->revision;
    t->wrap_known = t->filter_state = 0;
    t->failed_filters = 0;
    gxm.tex_bytes += bytes;
    sceGxmTextureInitLinearStrided(&t->gxm_tex, data, t->fmt, (uint32_t)w, (uint32_t)h, (uint32_t)stride * 4u);
    sceGxmTextureSetUAddrMode(&t->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&t->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetMagFilter(&t->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    invalidate_bound_tex(t);
    smbita_gxm_zgx_invalidate();
    smbita_load_prof_end(LOAD_TEXTURE, started);
}

static void gxm_tex_wrap(void *handle, int ws, int wt) {
    GxmTexture *t = (GxmTexture *)handle;
    if (!t) return;
    SceGxmTextureAddrMode u = t->is_swizzled || t->mips > 1 ? gxm_wrap(ws) : SCE_GXM_TEXTURE_ADDR_CLAMP;
    SceGxmTextureAddrMode v = t->is_swizzled || t->mips > 1 ? gxm_wrap(wt) : SCE_GXM_TEXTURE_ADDR_CLAMP;
    if (t->wrap_known && u == t->wrap_u && v == t->wrap_v) return;
    flush_batch();
    if (gear_scope) gear_drain();
    int u_result = sceGxmTextureSetUAddrMode(&t->gxm_tex, u);
    int v_result = sceGxmTextureSetVAddrMode(&t->gxm_tex, v);
    t->wrap_u = u;
    t->wrap_v = v;
    t->wrap_known = u_result == 0 && v_result == 0;
    invalidate_bound_tex(t);
}

static unsigned gxm_filter_state(const GxmTexture *t, int mip, int min, int mag) {
    /* Linear-strided descriptors share one min/mag filter field. */
    if (!t->is_swizzled && t->mips <= 1) return 1u + 2u * !!mag;
    int use_mips = t->mips > 1 && mip && min >= 2;
    return 1u + (min & 1) + 2u * !!mag + 4u * use_mips + 8u * (use_mips && min >= 4);
}

static void gxm_tex_lod(void *handle, int mip, int min, int mag, float lo, float hi, float bias, int aniso) {
    (void)lo; (void)hi; (void)bias; (void)aniso;
    GxmTexture *t = (GxmTexture *)handle;
    if (!t) return;
    int use_mips = t->mips > 1 && mip && min >= 2;
    int mip_filter = use_mips && min >= 4;
    unsigned state = gxm_filter_state(t, mip, min, mag);
    const unsigned bit = 1u << (state - 1u);
    if (state == t->filter_state || (t->failed_filters & bit)) return;
    flush_batch();
    if (gear_scope) gear_drain();
    SceGxmTexture desc = t->gxm_tex;
    const char *call = "sceGxmTextureSetMagFilter";
    int rc = sceGxmTextureSetMagFilter(&desc, mag ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
    if (rc == 0 && (t->is_swizzled || t->mips > 1)) {
        call = "sceGxmTextureSetMinFilter";
        rc = sceGxmTextureSetMinFilter(&desc, (min & 1) ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
    }
    if (rc == 0 && t->mips > 1) {
        call = "sceGxmTextureSetMipmapCount";
        rc = sceGxmTextureSetMipmapCount(&desc, use_mips ? (unsigned)t->mips : 1u);
        if (rc == 0) {
            call = "sceGxmTextureSetMipFilter";
            rc = sceGxmTextureSetMipFilter(&desc, mip_filter ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
        }
    }
    if (rc != 0) {
        t->failed_filters |= bit;
        gxm_record_error(call, rc, t, use_mips);
        return;
    }
    t->gxm_tex = desc;
    t->filter_state = state;
    invalidate_bound_tex(t);
}

static void gxm_bind_tex(int stage, void *handle) {
    if (stage < 0 || stage > 7) return;
    if (gxm.bound[stage] != (GxmTexture *)handle) {
        flush_vertex_batch();
        gxm.bound[stage] = (GxmTexture *)handle;
    }
}

static void gxm_viewport(int x, int y, int w, int h) {
    if (gxm.vp_x == x && gxm.vp_y == y && gxm.vp_w == w && gxm.vp_h == h) return;
    flush_batch();
    if (gear_scope) gear_drain();
    gxm.vp_x = x; gxm.vp_y = y; gxm.vp_w = w; gxm.vp_h = h;
    apply_viewport_scissor();
}

static void gxm_scissor(int x, int y, int w, int h) {
    if (gxm.sc_on && gxm.sc_x == x && gxm.sc_y == y && gxm.sc_w == w && gxm.sc_h == h) return;
    flush_batch();
    if (gear_scope) gear_drain();
    gxm.sc_on = 1; gxm.sc_x = x; gxm.sc_y = y; gxm.sc_w = w; gxm.sc_h = h;
    apply_viewport_scissor();
}

static SceGxmBlendFactor map_src_bf(int s) {
    static const SceGxmBlendFactor t[8] = {
        SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_DST_COLOR,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR, SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_DST_ALPHA,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA
    };
    return (s >= 0 && s <= 7) ? t[s] : SCE_GXM_BLEND_FACTOR_ONE;
}

static SceGxmBlendFactor map_dst_bf(int d) {
    static const SceGxmBlendFactor t[8] = {
        SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_SRC_COLOR,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_DST_ALPHA,
        SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA
    };
    return (d >= 0 && d <= 7) ? t[d] : SCE_GXM_BLEND_FACTOR_ZERO;
}

static void gxm_blend(int type, int src, int dst, int op) {
    if (gxm.blend_type == type && gxm.blend_src == src && gxm.blend_dst == dst && gxm.blend_op == op) return;
    flush_batch();
    gxm.blend_type = type; gxm.blend_src = src; gxm.blend_dst = dst; gxm.blend_op = op;
    if (type == GX_BM_NONE) {
        gxm.blend_key = 0;
        return;
    }
    SceGxmBlendFunc fn = (type == GX_BM_SUBTRACT || op == GX_BM_SUBTRACT) ?
                         SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT : SCE_GXM_BLEND_FUNC_ADD;
    gxm.blend_info.colorMask = SCE_GXM_COLOR_MASK_ALL;
    gxm.blend_info.colorFunc = fn;
    gxm.blend_info.alphaFunc = fn;
    gxm.blend_info.colorSrc = map_src_bf(src);
    gxm.blend_info.colorDst = map_dst_bf(dst);
    gxm.blend_info.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    gxm.blend_info.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    gxm.blend_key = 1u | ((uint32_t)(fn & 7) << 1) | ((uint32_t)(src & 7) << 4) | ((uint32_t)(dst & 7) << 8);
}

static void gxm_depth(int compare, int func, int update) {
    if (gxm.depth_cmp == compare && gxm.depth_func == func && gxm.depth_upd == update) return;
    flush_batch();
    if (gear_scope) gear_drain();
    gxm.depth_cmp = compare; gxm.depth_func = func; gxm.depth_upd = update;
    apply_depth_cull();
}

static void gxm_cull(int mode) {
    if (gxm.cull_mode == mode) return;
    flush_batch();
    gxm.cull_mode = mode;
    apply_depth_cull();
}

static void gxm_clear(const int *rect, uint32_t rgba, float z, int force) {
    if (gear_scope) gear_drain();
    if (background.active) {
        ++background.fallbacks;
        background_finish(1);
    }
    flush_batch();
    ensure_scene(0);
    if (!gxm.in_scene) return;
    /* Fullscreen or rect hardware clear via 2-triangle NDC quad */
    int low = background.enabled && background.phase == BG_LOW;
    unsigned target_w = low ? background.width : FB_W, target_h = low ? background.height : FB_H;
    float sx = (float)target_w / FB_W, sy = (float)target_h / FB_H;
    unsigned map_size = minimap_cache_target_size();
    if (map_size) target_w = target_h = map_size;
    if (rect) {
        int x0 = rect[0] < 0 ? 0 : rect[0];
        int y0 = (int)FB_H - (rect[1] + rect[3]);
        int x1 = rect[0] + rect[2] - 1;
        int y1 = (int)FB_H - rect[1] - 1;
        if (y0 < 0) y0 = 0;
        if (x1 >= (int)FB_W) x1 = (int)FB_W - 1;
        if (y1 >= (int)FB_H) y1 = (int)FB_H - 1;
        if (x0 > x1 || y0 > y1) return;
        x0=(int)floorf(x0*sx);y0=(int)floorf(y0*sy);
        x1=(int)ceilf((x1+1)*sx)-1;y1=(int)ceilf((y1+1)*sy)-1;
        sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_OUTSIDE, (uint32_t)x0, (uint32_t)y0, (uint32_t)x1, (uint32_t)y1);
    } else {
        sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, target_w - 1, target_h - 1);
    }
    sceGxmSetViewport(gxm.ctx, target_w * 0.5f, target_w * 0.5f, target_h * 0.5f, -(float)target_h * 0.5f, 0.0f, 1.0f);
    sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    SceGxmDepthWriteMode wm = (force || gxm.depth_upd) ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED;
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, wm);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, wm);

    sceGxmSetVertexProgram(gxm.ctx, gxm.clear_vprog);
    sceGxmSetFragmentProgram(gxm.ctx, gxm.clear_fprog);
    gxm.bound_vp = NULL; gxm.bound_fp = NULL;
    void *vb = NULL, *fb = NULL;
    sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
    sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
    if (vb && gxm.clear_u_z) sceGxmSetUniformDataF(vb, gxm.clear_u_z, 0, 1, &z);
    float col[4] = { (rgba >> 24) / 255.0f, ((rgba >> 16) & 255) / 255.0f, ((rgba >> 8) & 255) / 255.0f, (rgba & 255) / 255.0f };
    if (fb && gxm.clear_u_col) sceGxmSetUniformDataF(fb, gxm.clear_u_col, 0, 4, col);
    sceGxmSetVertexStream(gxm.ctx, 0, gxm.quad_ndc_vbo.ptr);
    sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, gxm.idx_quad.ptr, 6);

    apply_viewport_scissor();
    apply_depth_cull();
}

#include "gx_background_gxm.inc"
#include "gx_minimap_gxm.inc"
#include "gx_rigid_audit.inc"

/* GX can emit partial primitives. Submit only complete primitives and keep
 * both index streams within the U16 vertex range allocated at init. */
static unsigned gxm_draw_index_count(int prim, unsigned nverts,
                                     SceGxmPrimitiveType *type, unsigned *used) {
    if (nverts > GXM_INDEX_VERTICES) nverts = GXM_INDEX_VERTICES;
    *used = nverts;
    switch (prim) {
    case GXD_QUADS:
        *type = SCE_GXM_PRIMITIVE_TRIANGLES;
        *used = nverts - nverts % 4u;
        return *used / 4u * 6u;
    case GXD_TRIANGLES:
        *type = SCE_GXM_PRIMITIVE_TRIANGLES;
        *used = nverts - nverts % 3u;
        return *used;
    case GXD_TRISTRIP:
        *type = SCE_GXM_PRIMITIVE_TRIANGLE_STRIP;
        return nverts >= 3u ? nverts : 0;
    case GXD_TRIFAN:
        *type = SCE_GXM_PRIMITIVE_TRIANGLE_FAN;
        return nverts >= 3u ? nverts : 0;
    case GXD_POINTS:
        *type = SCE_GXM_PRIMITIVE_POINTS;
        return nverts;
    default:
        return 0;
    }
}

enum { WHALE_PROBE_SHADERS = 96 };
static struct {
    uint64_t shader;
    unsigned draws, replay, vertices, discard, broad, near_clip, coverage, depth_write, blended, ui, native;
    unsigned discard_broad, discard_near, discard_depth, discard_opaque, discard_blend_noop;
    unsigned independent_pass, independent_checked, min_alpha;
} whale_probe[WHALE_PROBE_SHADERS];
static unsigned whale_probe_count, whale_probe_untracked;

static float unlit_vertex_alpha_floor(const GxTevConsts *t, const float *v, unsigned count) {
    if (t->chan[1][0] || !t->chan[1][1]) return -1.0f;
    uint32_t lowest = 0x3f800000u;
    for (unsigned i = 0; i < count; ++i, v += 16) {
        uint32_t alpha;
        memcpy(&alpha, v + 9, sizeof alpha);
        if (!alpha || alpha > 0x3f800000u) return 0.0f;
        if (alpha < lowest) lowest = alpha;
    }
    float floor;
    memcpy(&floor, &lowest, sizeof floor);
    return floor;
}

static int whale_probe_active(void) {
    return smbita_core0_audit && (stage_probe.stage_id == 27 || story_select_scene) &&
        gxm.prof_frames % 120u == 107u && !minimap_cache_target_size();
}

/* Project vertex bounds on one audit frame. This is a viewport footprint,
 * without visibility or triangle coverage, so overlapping bounds only
 * identify where to test fill cost. */
static unsigned whale_draw_footprint(const GxDrawConsts *c, const float *v, unsigned count,
                                     int *near_clip) {
    float m[3][4];
    for (unsigned row = 0; row < 3; ++row) {
        const unsigned axis = row == 2 ? 3 : row;
        for (unsigned j = 0; j < 4; ++j) {
            const float *a = c->mv + 4u * j;
            m[row][j] = a[0] * c->proj[axis] + a[1] * c->proj[4u + axis] +
                a[2] * c->proj[8u + axis] + a[3] * c->proj[12u + axis];
        }
    }
    float lo[2] = {1.0f, 1.0f}, hi[2] = {-1.0f, -1.0f};
    unsigned front = 0;
    for (unsigned i = 0; i < count; ++i, v += 16) {
        float w = m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2] + m[2][3];
        if (w <= 1.0e-6f) continue;
        ++front;
        for (unsigned axis = 0; axis < 2; ++axis) {
            float p = (m[axis][0] * v[0] + m[axis][1] * v[1] +
                m[axis][2] * v[2] + m[axis][3]) / w;
            lo[axis] = fminf(lo[axis], p);
            hi[axis] = fmaxf(hi[axis], p);
        }
    }
    if (!front) return 0;
    /* The projected in-front points do not bound near-plane intersections. */
    if (front != count) {
        *near_clip = 1;
        return 0;
    }
    float x = fmaxf(0.0f, fminf(1.0f, hi[0]) - fmaxf(-1.0f, lo[0]));
    float y = fmaxf(0.0f, fminf(1.0f, hi[1]) - fmaxf(-1.0f, lo[1]));
    return (unsigned)(x * y * 250.0f);
}

static void whale_probe_draw(const VertEntry *ve, const FragEntry *fe, const GxDrawConsts *c,
                             const GxTevConsts *t, GxmTexture *const tex[8],
                             const void *stream, unsigned vertices) {
    unsigned i = 0;
    const unsigned ui = !c->mode[0] || c->mode[1] || diagnostic.pass == 2;
    const unsigned native = !(background.enabled && background.whole_scene && background.phase == BG_LOW);
    int discard = sceGxmProgramIsDiscardUsed(fe->prog) != 0;
    for (; i < whale_probe_count; ++i) {
        if (whale_probe[i].shader == fe->hash && (!story_select_scene ||
            (whale_probe[i].ui == ui && whale_probe[i].native == native))) break;
    }
    if (i == whale_probe_count) {
        if (i == WHALE_PROBE_SHADERS) { ++whale_probe_untracked; return; }
        ++whale_probe_count;
        whale_probe[i].shader = fe->hash;
        whale_probe[i].min_alpha = 255;
        whale_probe[i].ui = ui;
        whale_probe[i].native = native;
    }
    int near_clip = 0;
    unsigned coverage = (ve->key.depth_clamp & SMBITA_VERTEX_PLATFORM) ? 0 :
        whale_draw_footprint(c, stream, vertices, &near_clip);
    ++whale_probe[i].draws;
    whale_probe[i].replay += t == NULL;
    whale_probe[i].vertices += vertices;
    whale_probe[i].discard += discard;
    whale_probe[i].coverage += coverage;
    whale_probe[i].broad += coverage >= 500u;
    whale_probe[i].near_clip += near_clip;
    whale_probe[i].depth_write += gxm.depth_upd != 0;
    whale_probe[i].blended += gxm.blend_key != 0;
    if (!discard) return;
    whale_probe[i].discard_broad += coverage >= 500u;
    whale_probe[i].discard_near += near_clip;
    whale_probe[i].discard_depth += gxm.depth_upd != 0;
    unsigned minimum = 255;
    for (unsigned mask = fe->tex_mask; mask; mask &= mask - 1u) {
        const GxmTexture *texture = tex[__builtin_ctz(mask)];
        unsigned value = texture ? texture->min_alpha : 0;
        if (value < minimum) minimum = value;
    }
    if (minimum < whale_probe[i].min_alpha) whale_probe[i].min_alpha = minimum;
    whale_probe[i].discard_opaque += minimum == 255;
    if (!t) return;
    whale_probe[i].discard_blend_noop += smbita_gx_alpha_blend_zero(c,gxm.depth_upd,
        gxm.blend_type,gxm.blend_src,gxm.blend_dst,gxm.blend_op);
    if (t->misc[1]) {
        GxDrawCall draw = {.dc = c, .tc = t};
        const float floor = unlit_vertex_alpha_floor(t, stream, vertices);
        ++whale_probe[i].independent_checked;
        whale_probe[i].independent_pass +=
            !!(smbita_gx_alpha_independent(&draw, floor, NULL) & SMBITA_GX_ALPHA_PASSES);
    }
}

static void whale_probe_flush(unsigned frame) {
    for (unsigned i = 0; i < whale_probe_count; ++i) {
        const __typeof__(*whale_probe) *p = whale_probe + i;
        char row[512];
        int n = snprintf(row, sizeof row,
            "%s_DRAW frame=%u shader=%016llx draws=%u vertices=%u discard=%u broad=%u"
            " footprint=%u depth_write=%u blended=%u untracked=%u replay=%u near_clip=%u"
            " discard_broad=%u discard_near=%u discard_depth=%u discard_opaque=%u blend_noop=%u"
            " min_alpha=%u independent=%u/%u ui=%u native=%u",
            story_select_scene ? "STORY" : "WHALE", frame, (unsigned long long)p->shader, p->draws, p->vertices, p->discard,
            p->broad, p->coverage, p->depth_write, p->blended, whale_probe_untracked,
            p->replay, p->near_clip, p->discard_broad, p->discard_near, p->discard_depth,
            p->discard_opaque, p->discard_blend_noop, p->min_alpha, p->independent_pass, p->independent_checked,
            p->ui, p->native);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
    }
    memset(whale_probe, 0, whale_probe_count * sizeof *whale_probe);
    whale_probe_count = whale_probe_untracked = 0;
}

static void submit_draw_with_blob(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                        const GxDrawConsts *c, const GxTevConsts *t,
                        GxmTexture *const tex[8], int prim, int no_cull,
                        const void *vstream, const void *rstream, unsigned nverts, UniformTags tags,
                        const void *fragment_blob, unsigned fragment_bytes,
                        const void *vertex_blob, unsigned vertex_bytes) {
    platform_flush();
    SceGxmPrimitiveType type;
    unsigned used;
    unsigned index_count = gxm_draw_index_count(prim, nverts, &type, &used);
    if (!index_count) {
        ++gxm.prof_primitive_skipped;
        return;
    }
    if (used != nverts) ++gxm.prof_primitive_trimmed;

    int is_3d = c->mode[0] != 0 && c->mode[1] == 0 && diagnostic.pass != 2;
    if (diagnostic.mode == DIAG_HALF_3D && is_3d && (diagnostic.draw_3d++ & 1u)) {
        ++diagnostic.dropped;
        return;
    }

    if (diagnostic.trace_current && diagnostic.log) {
        FILE *out = diagnostic.log;
        for (unsigned i = 0; i < fe->n_blends; ++i) {
            if (fe->blends[i].fprog == fp && fe->blends[i].ve == ve) {
                fprintf(out, "pipeline_key=%08x\n", fe->blends[i].blend_key);
                break;
            }
        }
        fprintf(out, "frame=%u draw=%u menu_pass=%u prim=%d verts=%u blend=%d/%d/%d/%d "
                "gxm_blend=%u/%u/%u/%u/%u/%u fmt=UCHAR4 "
                "alpha=%u/%u/%u refs=0x%04x scissor=%d,%d,%d,%d,%d frag=%016llx gxp=%016llx samplers=%02x "
                "color_mask=%x depth=%d/%d/%d\n",
                gxm.prof_frames, gxm.draws, diagnostic.pass, prim, nverts,
                gxm.blend_type, gxm.blend_src, gxm.blend_dst, gxm.blend_op,
                gxm.blend_info.colorFunc, gxm.blend_info.colorSrc, gxm.blend_info.colorDst,
                gxm.blend_info.alphaFunc, gxm.blend_info.alphaSrc, gxm.blend_info.alphaDst,
                fe->key.acmp0, fe->key.acmp1, fe->key.acmp_op, c->acmp[3] & 65535,
                gxm.sc_on, gxm.sc_x, gxm.sc_y, gxm.sc_w, gxm.sc_h,
                (unsigned long long)fe->hash, (unsigned long long)fe->binary_hash, fe->tex_mask,
                diagnostic.mask_menu_dim_color ? SCE_GXM_COLOR_MASK_NONE : SCE_GXM_COLOR_MASK_ALL,
                gxm.depth_cmp, gxm.depth_func, gxm.depth_upd);
        fprintf(out, "  geometry stream=%p cull=%d no_cull=%d mode=%d/%d\n",
                vstream, gxm.cull_mode, no_cull, c->mode[0], c->mode[1]);
        fputs("  modelview", out);
        for (unsigned i = 0; i < 16; ++i) fprintf(out, " %.9g", (double)c->mv[i]);
        fputs("\n  projection", out);
        for (unsigned i = 0; i < 16; ++i) fprintf(out, " %.9g", (double)c->proj[i]);
        fputc('\n', out);
        unsigned points = nverts < 4u ? nverts : 4u;
        for (unsigned i = 0; i < points; ++i) {
            const float *p = (const float *)((const uint8_t *)vstream + i * 64u);
            fprintf(out, "  vertex=%u pos=%.9g,%.9g,%.9g\n", i, (double)p[0], (double)p[1], (double)p[2]);
        }
        for (unsigned i = 0; i < 8; ++i) {
            if (!(fe->tex_mask & (1u << i))) continue;
            if (!tex[i]) {
                fprintf(out, "  sampler=%u no GX texture\n", i);
                continue;
            }
            const SceGxmTexture *desc = &tex[i]->gxm_tex;
            unsigned type = sceGxmTextureGetType(desc);
            const void *address = sceGxmTextureGetData(desc);
            unsigned stride = type == SCE_GXM_TEXTURE_LINEAR_STRIDED ? sceGxmTextureGetStride(desc) : 0;
            fprintf(out, "  sampler=%u format=%08x type=%08x w=%u h=%u stride_bytes=%u "
                    "mips=%u addr=%p mod16=%u mod64=%u heap_offset=%u bytes=%u sampler_state=%u/%u/%u/%u\n",
                    i, sceGxmTextureGetFormat(desc), type, sceGxmTextureGetWidth(desc), sceGxmTextureGetHeight(desc),
                    stride, sceGxmTextureGetMipmapCount(desc), address, (unsigned)((uintptr_t)address & 15u),
                    (unsigned)((uintptr_t)address & 63u), (unsigned)tex[i]->offset, (unsigned)tex[i]->bytes,
                    sceGxmTextureGetUAddrMode(desc), sceGxmTextureGetVAddrMode(desc),
                    sceGxmTextureGetMinFilter(desc), sceGxmTextureGetMagFilter(desc));
        }
    }

    uint64_t t1 = !rt_enabled && g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
    if (gxm.bound_vp != ve->vprog) { sceGxmSetVertexProgram(gxm.ctx, ve->vprog); gxm.bound_vp = ve->vprog; }
    if (gxm.bound_fp != fp) { sceGxmSetFragmentProgram(gxm.ctx, fp); gxm.bound_fp = fp; }

    void *vb = NULL;
    int uniform_rc=sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
    if(uniform_rc<0 || !vb) {gxm_fail("ReserveVertexDefaultUniformBuffer",uniform_rc<0?uniform_rc:-1);return;}
    if (vertex_bytes) memcpy(vb, vertex_blob, vertex_bytes);
    else uniform_plan_upload(&ve->uniforms, vb, c, t, tex);
    if (fe->has_unifs) {
        void *fb = NULL;
        uniform_rc=sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
        if(uniform_rc<0 || !fb) {gxm_fail("ReserveFragmentDefaultUniformBuffer",uniform_rc<0?uniform_rc:-1);return;}
        if (fragment_bytes) {
            memcpy(fb,fragment_blob,fragment_bytes);
            ++native_packet_blobs;
        } else {
            uniform_plan_upload(&fe->uniforms, fb, c, t, tex);
        }
    }
    for (uint8_t tm = fe->tex_mask; tm; ) {
        int i = __builtin_ctz(tm);
        tm &= (uint8_t)(tm - 1u);
        if (tex[i] && gxm.bound_gxm_tex[i] != tex[i]) {
            const SceGxmTexture *descriptor = rt_draw_descriptors && rt_draw_textures[i] == tex[i]
                ? rt_draw_descriptors + i : &tex[i]->gxm_tex;
            sceGxmSetFragmentTexture(gxm.ctx, (uint32_t)i, descriptor);
            gxm.bound_gxm_tex[i] = tex[i];
        }
    }

    int restore_cull = 0;
    if (no_cull && gxm.cull_mode != GX_CULL_NONE) {
        sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
        restore_cull = 1;
    }

    sceGxmSetVertexStream(gxm.ctx, 0, vstream);
    if (ve->key.has_uvrect && rstream) sceGxmSetVertexStream(gxm.ctx, 1, rstream);

    const void *indices = prim == GXD_QUADS ? gxm.idx_quad.ptr : gxm.idx_linear.ptr;
    int rc = sceGxmDraw(gxm.ctx, type, SCE_GXM_INDEX_FORMAT_U16, indices, index_count);
    if (restore_cull) apply_depth_cull();
    if (rc < 0) {
        gxm_fail("sceGxmDraw", rc);
        return;
    }
    if (rigid_audit_active)
        rigid_audit_draw(ve, fe, fp, c, t, tex, prim, no_cull, vstream, used);
    if ((is_3d || story_select_scene) && whale_probe_active())
        whale_probe_draw(ve, fe, c, t, tex, vstream, used);

    if (!rt_enabled && g_smbita_prof_sample) gxm.prof_flush_us += sceKernelGetSystemTimeWide() - t1;
    uintptr_t stream=(uintptr_t)vstream,base=(uintptr_t)gxm.static_vbo.ptr;
    if((stream>=base && stream<base+STATIC_VBO_BYTES) || (ve->key.depth_clamp & SMBITA_VERTEX_PLATFORM)) {
        ++gxm.prof_static_submits;gxm.prof_static_submit_vertices+=used;
    } else {
        ++gxm.prof_dynamic_submits;gxm.prof_dynamic_submit_vertices+=used;
    }
    ++gxm.draws; ++gxm.prof_draws;
}

#include "gx_platform_batch.inc"

static void submit_draw(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                        const GxDrawConsts *c, const GxTevConsts *t,
                        GxmTexture *const tex[8], int prim, int no_cull,
                        const void *vstream, const void *rstream, unsigned nverts, UniformTags tags) {
    if (!rstream && platform_record(ve,fe,fp,c,t,tex,prim,no_cull,vstream,nverts)) return;
    submit_draw_with_blob(ve,fe,fp,c,t,tex,prim,no_cull,vstream,rstream,nverts,tags,NULL,0,NULL,0);
}

static void flush_vertex_batch(void) {
    if (!gxm.pend_active) return;
    gxm.pend_active = 0;
    const void *v = (uint8_t *)gxm.dyn_vbo.ptr +
        ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.pend_start) * 64u;
    const void *r = gxm.pend_has_rects ? (uint8_t *)gxm.dyn_rect.ptr +
        ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.pend_start) * 16u : NULL;
    submit_draw(gxm.pend_ve, gxm.pend_fe, gxm.pend_fp, &gxm.pend_dc, &gxm.pend_tc,
        gxm.pend_tex, gxm.pend_prim, gxm.pend_no_cull, v, r, gxm.pend_nverts,gxm.pend_tags);
}

static void flush_batch(void) {
    flush_vertex_batch();
    platform_flush();
}

static int can_batch(const GxDrawCall *d) {
    if (diagnostic.trace_current || diagnostic.mode == DIAG_HALF_3D) return 0;
    return (d->prim == GXD_TRIANGLES && d->nverts % 3 == 0) ||
           (d->prim == GXD_QUADS && d->nverts % 4 == 0) || d->prim == GXD_POINTS;
}

static void queue_draw(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                       const GxDrawCall *d, unsigned start,UniformTags tags) {
    int batchable = can_batch(d);
    int same = batchable && gxm.pend_active && gxm.pend_ve == ve && gxm.pend_fe == fe &&
        gxm.pend_fp == fp && gxm.pend_prim == d->prim && gxm.pend_no_cull == d->no_cull &&
        gxm.pend_has_rects == (d->rects != NULL) &&
        gxm.pend_start + gxm.pend_nverts == start &&
        gxm.pend_nverts + (unsigned)d->nverts <= GXM_INDEX_VERTICES &&
        !memcmp(&gxm.pend_dc, d->dc, sizeof gxm.pend_dc) &&
        (gxm.pend_tc_serial == d->tc_serial || !memcmp(&gxm.pend_tc, d->tc, sizeof gxm.pend_tc)) &&
        !memcmp(gxm.pend_tex, gxm.bound, sizeof gxm.pend_tex);
    if (same) {
        gxm.pend_nverts += (unsigned)d->nverts;
        ++gxm.prof_batch_saved;
        if(ve->key.depth_clamp & SMBITA_VERTEX_PARTICLE)++particle_saved;
        return;
    }
    flush_batch();
    if (!batchable) {
        const void *v = (uint8_t *)gxm.dyn_vbo.ptr +
            ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + start) * 64u;
        const void *r = d->rects ? (uint8_t *)gxm.dyn_rect.ptr +
            ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + start) * 16u : NULL;
        submit_draw(ve, fe, fp, d->dc, d->tc, gxm.bound, d->prim, d->no_cull, v, r, (unsigned)d->nverts,tags);
        return;
    }
    gxm.pend_active = 1;
    gxm.pend_start = start;
    gxm.pend_nverts = (unsigned)d->nverts;
    gxm.pend_prim = d->prim;
    gxm.pend_no_cull = d->no_cull;
    gxm.pend_has_rects = d->rects != NULL;
    gxm.pend_ve = ve; gxm.pend_fe = fe; gxm.pend_fp = fp;
    gxm.pend_dc = *d->dc;
    gxm.pend_tc = *d->tc;
    gxm.pend_tc_serial = d->tc_serial;
    gxm.pend_tags=tags;
    memcpy(gxm.pend_tex, gxm.bound, sizeof gxm.pend_tex);
}

#include "gx_alpha_audit.inc"

/* The core's full TEV serial covers the alpha registers, combiners, channel
 * selection and constants. Other producers can supply temporary TEV blocks.
 * Texture identity is irrelevant here: only these alpha bounds enter the proof. */
static struct {
    unsigned serial, valid_maps, bound, opaque, properties;
    int compare[4], vertex_one, valid;
    uint8_t minimum[8];
    SmbitaAlphaProof proof;
} alpha_memo;
static unsigned alpha_memo_hits;

static unsigned draw_alpha_properties(const GxDrawCall *d, unsigned bound, unsigned opaque,
                                      const uint8_t minimum[8], int vertex_one, SmbitaAlphaProof *proof) {
    if (rt_enabled ? d->tc != rt_core_tev : !(&g_smbita_core_tev_constants && d->tc == g_smbita_core_tev_constants))
        return smbita_gx_alpha_properties_vertices(d,bound,opaque,minimum,vertex_one,proof);
    /* Called for the safe-alpha 3D policy only. Keep mode explicit in case
     * a diagnostic selects this policy for a different draw class. */
    if (!d->dc->mode[0] || d->dc->mode[1])
        return smbita_gx_alpha_properties_vertices(d,bound,opaque,minimum,vertex_one,proof);
    unsigned maps = (unsigned)d->dc->tg2[1];
    if (alpha_memo.valid && alpha_memo.serial == d->tc_serial && alpha_memo.valid_maps == maps &&
        alpha_memo.vertex_one == vertex_one && alpha_memo.bound == bound && alpha_memo.opaque == opaque &&
        !memcmp(alpha_memo.compare,d->dc->acmp,sizeof alpha_memo.compare) &&
        !memcmp(alpha_memo.minimum,minimum,sizeof alpha_memo.minimum)) {
        *proof = alpha_memo.proof;
        ++alpha_memo_hits;
        return alpha_memo.properties;
    }
    unsigned result = smbita_gx_alpha_properties_vertices(d,bound,opaque,minimum,vertex_one,proof);
    alpha_memo.serial = d->tc_serial;
    alpha_memo.valid_maps = maps;
    alpha_memo.vertex_one = vertex_one;
    alpha_memo.bound = bound;
    alpha_memo.opaque = opaque;
    memcpy(alpha_memo.compare,d->dc->acmp,sizeof alpha_memo.compare);
    memcpy(alpha_memo.minimum,minimum,sizeof alpha_memo.minimum);
    alpha_memo.proof = *proof;
    alpha_memo.properties = result;
    alpha_memo.valid = 1;
    return result;
}
#include "gx_native_draw_packets.inc"
#include "gx_zero_gx.inc"

/* Keep the original vertex stride so pending batches can still merge. Only
 * transfer cache lines containing shader inputs into the uncached GPU ring.
 * Stream 1 (UI atlas rectangles) is independently owned and copied. */
static void copy_dynamic_vertices(void *dest, const void *source, unsigned count, unsigned bytes) {
    uint8_t *out = dest;
    const uint8_t *in = source;
    if (bytes == 0 || bytes > 48 || count < 16) {
        memcpy(out, in, (size_t)count * 64);
        return;
    }
    for (unsigned i = 0; i < count; ++i, in += 64, out += 64) {
        memcpy(out, in, 16);
        if (bytes > 16) memcpy(out + 16, in + 16, 16);
        if (bytes > 32) memcpy(out + 32, in + 32, 16);
    }
}

static int gxm_stream_offset(const void *vertices,unsigned count,const void *rects,unsigned *offset) {
    if(!count || rects || !gxm.dyn_vbo.ptr) return 0;
    uintptr_t base=(uintptr_t)gxm.dyn_vbo.ptr+(size_t)gxm.ring_slot*DYN_VERTS_PER_SLOT*64u;
    uintptr_t address=(uintptr_t)vertices;
    if(address<base || (address-base)%64u) return 0;
    size_t start=(address-base)/64u;
    if(start>gxm.dyn_vert_pos || count>gxm.dyn_vert_pos-start) return 0;
    *offset=(unsigned)start;return 1;
}

#include "gx_gear_packets.inc"

static void gxm_draw(const GxDrawCall *d) {
    if (!gxm.ready || !d || !d->dc || !d->tc || !d->verts || d->nverts <= 0 || d->nverts > GX_MAX_BATCH_VERTS) return;
    if (gear_scope && !gear_accept) gear_drain();
    int actor_reference = rt_enabled ? rt_actor_reference != 0 :
        (&g_smbita_actor_reference && g_smbita_actor_reference);
    if (!actor_reference && !static_draw_visible(d)) {
        /* Keep view-dependent omissions out of reusable shape packets. */
        if (zgx.capturing) zgx.capturing->failed = 1;
        return;
    }
    GxDrawCall particle_draw;GxDrawConsts particle_constants;GxTevConsts particle_tev;
    float particle_vertices[36*16];int particle_alpha_one=0,particle_path=0;
    if(particle_enabled && (rt_enabled ? rt_particle_hint != 0 :
        (&g_smbita_particle_hint && g_smbita_particle_hint)) && !diagnostic.trace_current) {
        GxFragKey key;unsigned mask=smbita_cg_make_frag_key(d,&key);
        uint64_t begin=smbita_load_prof_start();
        /* The five audited paper models use this pair of projected specular
         * coordinates. Other layouts retain the original path, so a novel
         * layout cannot trigger a particle shader compilation during play. */
        int reason=mask!=3 || key.tc_proj_mask!=3 ? PARTICLE_TEXGEN :
            smbita_particle_prepare(d,mask,&particle_draw,&particle_constants,&particle_tev,particle_vertices,&particle_alpha_one);
        if(begin)particle_prepare_us+=sceKernelGetSystemTimeWide()-begin;
        if(!reason) {d=&particle_draw;++particle_prepared;particle_path=1;}
        else {++particle_fallback;if((unsigned)reason<PARTICLE_REASONS)++particle_rejections[reason];}
    }
    if (background.active && !background_compatible()) {
        /* Non-source-over effects retain their original native blend order. */
        ++background.fallbacks;
        background_finish(1);
    }
    if (background.active || (background.enabled && background.whole_scene && background.phase == BG_LOW))
        ++background.low_draws;
    int native_target=!(background.enabled && background.whole_scene && background.phase==BG_LOW);
    int scene_3d=d->dc->mode[0]!=0 && d->dc->mode[1]==0;
    if(native_target) {if(scene_3d)++native_3d_draws;else ++native_ui_draws;}
    else if(!scene_3d)++reduced_ui_draws;
    if (diagnostic.mode == DIAG_MENU_BACKGROUND && diagnostic.trace_current && diagnostic.pass != 1) return;
    ensure_scene(0);
    if (!gxm.in_scene) return;

    uint64_t t0 = !rt_enabled && g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    UniformTags tags={0};
    if (rt_enabled) {
        if (t == rt_core_tev) tags = (UniformTags){rt_projection_serial, rt_lighting_serial, rt_fog_serial};
    } else if(&g_smbita_core_draw_constants && c==g_smbita_core_draw_constants &&
       &g_smbita_core_tev_constants && t==g_smbita_core_tev_constants &&
       &g_smbita_projection_serial && &g_smbita_lighting_serial && &g_smbita_fog_serial)
        tags=(UniformTags){g_smbita_projection_serial,g_smbita_lighting_serial,g_smbita_fog_serial};
    unsigned stage_render = STAGE_RENDER_NORMAL;
    int alpha_elided = 0;
    int alpha_strategy = SMBITA_ALPHA_STANDARD;
    int blend_elided = 0;
    stage_render=smbita_render_policy(main_game_render,c->mode[0]!=0 && c->mode[1]==0,
        diagnostic.pass,stage_probe.enabled && !stage_probe.live && stage_probe.active,
        stage_probe.active ? stage_probe.passes[stage_probe.pass].render : STAGE_RENDER_NORMAL);
    if (actor_reference && stage_render==STAGE_RENDER_SAFE_ALPHA)
        stage_render=STAGE_RENDER_NORMAL;
    if (rt_enabled && zgx.capturing && zgx.capturing->render_policy != stage_render)
        zgx.capturing->failed = 1;
    if(stage_probe.enabled && stage_probe.active) ++stage_probe.draws;
    if (gear_scope) {
        if (gear_accept && !particle_path && !actor_reference && gear_enqueue(d, stage_render)) return;
        gear_drain();
    }
    NativeDrawPacket *packet = particle_path || zgx.capturing || actor_reference ?
        NULL : native_packet_slot(d,stage_render);
    if (packet && native_packet_match(packet,d,stage_render)) {
        ++native_packet_hits;
        if (stage_render==STAGE_RENDER_SAFE_ALPHA) {
            ++safe_scene_draws;
            const unsigned strategy=packet->alpha_strategy;
            stage_probe.alpha_zero += strategy==SMBITA_ALPHA_BLEND_ZERO;
            stage_probe.alpha_white += strategy==SMBITA_ALPHA_BLEND_WHITE;
            stage_probe.alpha_fast += strategy==SMBITA_ALPHA_THRESHOLD;
            stage_probe.blend_elided += packet->blend_elided!=0;
            stage_probe.alpha_elided += packet->alpha_elided || strategy>=SMBITA_ALPHA_BLEND_ZERO;
            stage_probe.alpha_kept += !packet->alpha_elided && strategy<SMBITA_ALPHA_BLEND_ZERO;
        }
        native_packet_fragment_update(packet,c,t,0);
        flush_batch();
        gxm.cur_fverts+=(unsigned)d->nverts;
        ++gxm.prof_static_hits;
        gxm.prof_static_vertices+=(unsigned)d->nverts;
        if(!rt_enabled && g_smbita_prof_sample)gxm.prof_draw_us+=sceKernelGetSystemTimeWide()-t0;
        submit_draw_with_blob(packet->ve,packet->fe,packet->fp,c,t,gxm.bound,d->prim,d->no_cull,
                              d->verts,NULL,(unsigned)d->nverts,tags,packet->fragment,packet->fragment_bytes,NULL,0);
        return;
    }
    if (packet) ++native_packet_misses;
    if (stage_render!=STAGE_RENDER_NORMAL) {
        if (stage_render == STAGE_RENDER_SAFE_ALPHA) {
            ++safe_scene_draws;
            unsigned bound = 0, opaque = 0;
            uint8_t minimum[8]={0};
            for (unsigned valid = (unsigned)c->tg2[1] & 255u; valid; valid &= valid - 1u) {
                unsigned i = (unsigned)__builtin_ctz(valid);
                const GxmTexture *tex = gxm.bound[i];
                if (!tex) continue;
                bound |= 1u << i;
                minimum[i]=tex->min_alpha;
                /* This format supplies constant alpha even after filtering. An
                 * updated RGBA texture drops out of the proof automatically. */
                if (tex->fmt == SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB) opaque |= 1u << i;
            }
            SmbitaAlphaProof proof;
            int vertex_alpha_one=!t->chan[1][0] && t->chan[1][1] && (particle_alpha_one || static_vertex_alpha_one(d));
            unsigned properties = draw_alpha_properties(d, bound, opaque, minimum,vertex_alpha_one,&proof);
            alpha_elided = (properties & SMBITA_GX_ALPHA_PASSES) != 0;
            if (!alpha_elided && t->misc[1] && smbita_core0_feature(256u)) {
                const float floor = vertex_alpha_one ? 1.0f :
                    unlit_vertex_alpha_floor(t, d->verts, (unsigned)d->nverts);
                alpha_elided = (smbita_gx_alpha_independent(d, floor, &proof) & SMBITA_GX_ALPHA_PASSES) != 0;
            }
            if (!alpha_elided && smbita_gx_alpha_fast_test(c,NULL)) {
                alpha_strategy=smbita_gx_alpha_blend_zero(c,gxm.depth_upd,gxm.blend_type,
                    gxm.blend_src,gxm.blend_dst,gxm.blend_op)
                    ? SMBITA_ALPHA_BLEND_ZERO : smbita_gx_alpha_blend_white(c,gxm.depth_upd,
                        gxm.blend_type,gxm.blend_src,gxm.blend_dst,gxm.blend_op)
                    ? SMBITA_ALPHA_BLEND_WHITE : SMBITA_ALPHA_THRESHOLD;
            }
            stage_probe.alpha_zero += alpha_strategy==SMBITA_ALPHA_BLEND_ZERO;
            stage_probe.alpha_white += alpha_strategy==SMBITA_ALPHA_BLEND_WHITE;
            stage_probe.alpha_fast += alpha_strategy==SMBITA_ALPHA_THRESHOLD;
            alpha_audit_draw(d,bound,opaque,minimum,properties,&proof,alpha_strategy);
            /* At alpha 1, source-over writes exactly the source RGBA. */
            blend_elided = (properties & SMBITA_GX_ALPHA_OPAQUE) &&
                gxm.blend_type == GX_BM_BLEND && gxm.blend_src == GX_BL_SRCALPHA &&
                gxm.blend_dst == GX_BL_INVSRCALPHA && gxm.blend_op == 0;
            stage_probe.blend_elided += blend_elided != 0;
            stage_probe.alpha_elided += alpha_elided || alpha_strategy>=SMBITA_ALPHA_BLEND_ZERO;
            stage_probe.alpha_kept += !alpha_elided && alpha_strategy<SMBITA_ALPHA_BLEND_ZERO;
        }
    }
    if (story_select_scene && smbita_core0_feature(SMBITA_CORE0_STORY_UI_ALPHA) &&
        c->mode[1] && c->mode[2] && gxm.bound[0] && smbita_gx_alpha_fast_test(c, NULL)) {
        const float threshold = smbita_gx_alpha_threshold(c);
        const float scale = c->tev_c0[3], bias = c->tev_c1[3];
        /* UI alpha is saturate(half(tex.a) * half(scale) + half(bias)).
         * With nonnegative [0,1] inputs, a 1/256 margin covers half rounding
         * in the sample, uniforms, multiply and add. Leave ambiguous edges
         * in the shader, including any discard that protects depth writes. */
        const float minimum = gxm.bound[0]->min_alpha * (1.0f / 255.0f);
        if (threshold == 0.0f || (threshold <= 1.0f && scale >= 0.0f && scale <= 1.0f &&
            bias >= 0.0f && bias <= 1.0f && minimum * scale + bias >= threshold + 1.0f / 256.0f))
            alpha_elided = 1;
        else if (smbita_gx_alpha_blend_zero(c, gxm.depth_upd, gxm.blend_type,
                                           gxm.blend_src, gxm.blend_dst, gxm.blend_op))
            alpha_strategy = SMBITA_ALPHA_BLEND_ZERO;
        else
            alpha_strategy = SMBITA_ALPHA_THRESHOLD;
    }
    uint8_t fog_t = (c->fog[0] >= 0.5f) ? (uint8_t)(((int)(c->fog[0] + 0.5f)) & 7) : 0;
    if (c->fog[0] >= 0.5f && fog_t == 0) fog_t = 2;
    uint8_t dcl = (uint8_t)((d->depth_clamp != 0) | (particle_path?SMBITA_VERTEX_PARTICLE:0));
    uint8_t has_r = (uint8_t)(d->rects != NULL);
    uint32_t blend_key = gxm.blend_key;
    if (blend_elided) blend_key = 0;
    if (diagnostic.mask_menu_dim_color) blend_key |= BLEND_KEY_NO_COLOR_WRITES;
    /* GX's depth-only minimap quad leaves RGB intact. The GXM blend patch
     * normally still writes alpha, which would make a cached rectangle opaque. */
    if (map_cache.active && blend_key &&
        gxm.blend_info.colorFunc == SCE_GXM_BLEND_FUNC_ADD &&
        gxm.blend_info.colorSrc == SCE_GXM_BLEND_FACTOR_ZERO &&
        gxm.blend_info.colorDst == SCE_GXM_BLEND_FACTOR_ONE)
        blend_key |= BLEND_KEY_NO_COLOR_WRITES;
    const uint8_t cheap_liquid = !rt_enabled && &smbita_distant_liquid && smbita_distant_liquid &&
        scene_3d && gxm.depth_upd && !blend_key && t->misc[1] &&
        (alpha_elided || (c->acmp[0] == GX_ALWAYS && c->acmp[1] == GX_ALWAYS));
    cheap_liquid_draws += cheap_liquid;

    VertEntry *ve = NULL;
    FragEntry *fe = NULL;
    SceGxmFragmentProgram *fp = NULL;
    const int reuse_shader = !rt_enabled || t == rt_core_tev;
    const GxTevConsts *shader_identity = rt_enabled ? NULL : t;
    unsigned shader_serial = rt_enabled ? rt_shader_serial : (&g_smbita_shader_structure_serial && &g_smbita_core_tev_constants &&
        t == g_smbita_core_tev_constants) ? g_smbita_shader_structure_serial : d->tc_serial;
    if (reuse_shader && gxm.has_last_sh &&
        gxm.last_alpha_elided == alpha_elided &&
        gxm.last_alpha_strategy == alpha_strategy &&
        gxm.last_shader_constants == shader_identity && gxm.last_shader_serial == shader_serial &&
        gxm.last_blend_key == blend_key &&
        gxm.last_fog_type == fog_t &&
        gxm.last_dclamp == dcl &&
        gxm.last_rects == has_r &&
        gxm.last_liquid == cheap_liquid &&
        memcmp(gxm.last_mode, c->mode, sizeof gxm.last_mode) == 0 &&
        memcmp(gxm.last_tg, c->tg, sizeof gxm.last_tg) == 0 &&
        memcmp(gxm.last_tg2, c->tg2, sizeof gxm.last_tg2) == 0 &&
        memcmp(gxm.last_acmp, c->acmp, sizeof gxm.last_acmp) == 0) {
        ve = gxm.last_ve;
        fe = gxm.last_fe;
        fp = gxm.last_fp;
        ++gxm.prof_shader_reused;
        gxm.prof_shader_uniform_reused += gxm.last_tc_serial != d->tc_serial;
    } else {
        ++gxm.prof_shader_lookups;
        GxFragKey fkey;
        uint8_t tc_mask;
        if (cheap_liquid) {
            GxTevConsts liquid_tev = *t;
            liquid_tev.misc[1] = 0;
            GxDrawCall liquid = *d;
            liquid.tc = &liquid_tev;
            tc_mask = smbita_cg_make_frag_key(&liquid, &fkey);
        } else {
            tc_mask = smbita_cg_make_frag_key(d, &fkey);
        }
        fkey.st[0].alpha_strategy=(uint8_t)alpha_strategy;
        fkey.st[1].alpha_strategy=shared_fragment_enabled && fkey.fog_type!=0;
        if (diagnostic.mode == DIAG_NO_ALPHA_TEST || stage_render == STAGE_RENDER_ALPHA_OFF || alpha_elided) {
            fkey.acmp0 = fkey.acmp1 = GX_ALWAYS;
            fkey.acmp_op = 0;
        }
        if (diagnostic.mode == DIAG_SOLID_3D && c->mode[0] != 0 && c->mode[1] == 0) {
            fkey.diagnostic_solid = 1;
        }
        GxVertKey vkey;
        smbita_cg_make_vert_key(d, tc_mask, &vkey);
        if(particle_path)smbita_cg_make_particle_vert_key(&vkey,&vkey);
        if (stage_render == STAGE_RENDER_SOLID) {
            /* Keep the original vertex program and draw, with one fragment program. */
            memset(&fkey, 0, sizeof fkey);
            fkey.diagnostic_solid = 1;
        }
        ve = get_vert_prog(&vkey);
        fe = get_frag_prog(&fkey);
        if (!ve || !fe) return;
        fp = get_blended_frag(fe, ve, blend_key);
        if (!fp) return;
        gxm.has_last_sh = reuse_shader;
        gxm.last_alpha_elided = alpha_elided;
        gxm.last_alpha_strategy = alpha_strategy;
        gxm.last_shader_serial = shader_serial;
        gxm.last_shader_constants = shader_identity;
        gxm.last_blend_key = blend_key;
        gxm.last_fog_type = fog_t;
        gxm.last_dclamp = dcl;
        gxm.last_rects = has_r;
        gxm.last_liquid = cheap_liquid;
        memcpy(gxm.last_mode, c->mode, sizeof gxm.last_mode);
        memcpy(gxm.last_tg, c->tg, sizeof gxm.last_tg);
        memcpy(gxm.last_tg2, c->tg2, sizeof gxm.last_tg2);
        memcpy(gxm.last_acmp, c->acmp, sizeof gxm.last_acmp);
        gxm.last_ve = ve;
        gxm.last_fe = fe;
        gxm.last_fp = fp;
    }
    gxm.last_tc_serial = d->tc_serial;

    gxm.cur_fverts += (unsigned)d->nverts;

    /* Zero-copy if d->verts is already in our static GPU VBO pool! */
    uintptr_t va = (uintptr_t)d->verts;
    uintptr_t sb = (uintptr_t)gxm.static_vbo.ptr;
    if (va >= sb && va < sb + STATIC_VBO_BYTES) {
        flush_vertex_batch();
        if (zgx.capturing) zgx_record_draw(ve, fe, fp, d, c, t);
        if (packet) {
            native_packet_save(packet,d,stage_render,ve,fe,fp,alpha_elided,alpha_strategy,blend_elided,0);
            native_packet_fragment_update(packet,c,t,1);
        }
        ++gxm.prof_static_hits;
        gxm.prof_static_vertices+=(unsigned)d->nverts;
        if (!rt_enabled && g_smbita_prof_sample) gxm.prof_draw_us += sceKernelGetSystemTimeWide() - t0;
        submit_draw(ve, fe, fp, c, t, gxm.bound, d->prim, d->no_cull, d->verts, NULL, (unsigned)d->nverts,tags);
        return;
    }

    if (zgx.capturing) {
        if (rt_enabled && zgx.capturing->is_deform) zgx_record_draw(ve, fe, fp, d, c, t);
        else zgx.capturing->failed = 3; /* static stream not resident yet */
    }
    platform_flush();
    ++gxm.prof_dyn_hits;
    gxm.prof_dynamic_vertices+=(unsigned)d->nverts;

    /* Fresh actor output can already occupy this frame's reserved ring range.
     * No lifetime is shortened: the normal slot completion wait owns it. */
    unsigned stream_start=0;
    if(SMBITA_DIRECT_STREAM_ENABLED && gxm_stream_offset(d->verts,(unsigned)d->nverts,d->rects,&stream_start)) {
        ++gxm.prof_stream_draws;gxm.prof_stream_vertices+=(unsigned)d->nverts;
        if(!rt_enabled && g_smbita_prof_sample)gxm.prof_draw_us+=sceKernelGetSystemTimeWide()-t0;
        queue_draw(ve,fe,fp,d,stream_start,tags);
        return;
    }

    if (gxm.dyn_vert_pos + (unsigned)d->nverts > DYN_VERTS_PER_SLOT) {
        flush_batch();
        /* Preserve unusually large scenes without overwriting submitted data.
         * This allocation stays alive until this slot's completion word. */
        OverflowVertices *extra = calloc(1, sizeof *extra);
        size_t vertex_bytes = (size_t)d->nverts * 64u;
        size_t rect_bytes = d->rects ? (size_t)d->nverts * 16u : 0;
        if (!extra || !gpu_alloc(&extra->memory, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                vertex_bytes + rect_bytes, 0)) {
            free(extra);
            gxm_fail("dynamic vertex overflow allocation", -1);
            return;
        }
        extra->next = gxm.overflow[gxm.ring_slot];
        gxm.overflow[gxm.ring_slot] = extra;
        copy_dynamic_vertices(extra->memory.ptr, d->verts, (unsigned)d->nverts, ve->vertex_copy_bytes);
        void *rects = rect_bytes ? (uint8_t *)extra->memory.ptr + vertex_bytes : NULL;
        if (rects) memcpy(rects, d->rects, rect_bytes);
        if (!rt_enabled && g_smbita_prof_sample) gxm.prof_draw_us += sceKernelGetSystemTimeWide() - t0;
        submit_draw(ve, fe, fp, c, t, gxm.bound, d->prim, d->no_cull,
                    extra->memory.ptr, rects, (unsigned)d->nverts,tags);
        return;
    }
    unsigned start = gxm.dyn_vert_pos;
    size_t voff = ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.dyn_vert_pos) * 64u;
    void *vdst = (uint8_t *)gxm.dyn_vbo.ptr + voff;
    copy_dynamic_vertices(vdst, d->verts, (unsigned)d->nverts, ve->vertex_copy_bytes);
    if (ve->key.has_uvrect && d->rects) {
        size_t roff = ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.dyn_vert_pos) * 16u;
        void *rdst = (uint8_t *)gxm.dyn_rect.ptr + roff;
        memcpy(rdst, d->rects, (size_t)d->nverts * 16u);
    }
    gxm.dyn_vert_pos += (unsigned)d->nverts;
    if (!rt_enabled && g_smbita_prof_sample) gxm.prof_draw_us += sceKernelGetSystemTimeWide() - t0;
    queue_draw(ve, fe, fp, d, start,tags);
}

unsigned smbita_gxm_minimap_terrain_limit(void) {
    return GX_MAX_BATCH_VERTS;
}

void smbita_gxm_draw_minimap_terrain(const GxDrawCall *draw) {
    int blend_type = gxm.blend_type, blend_src = gxm.blend_src;
    int blend_dst = gxm.blend_dst, blend_op = gxm.blend_op;
    int compare = gxm.depth_cmp, depth_func = gxm.depth_func, depth_write = gxm.depth_upd;
    int cull = gxm.cull_mode;
    gxm_blend(GX_BM_NONE, 0, 0, 0);
    gxm_depth(1, 3, 1);
    gxm_cull(0);
    gxm_draw(draw);
    gxm_cull(cull);
    gxm_depth(compare, depth_func, depth_write);
    gxm_blend(blend_type, blend_src, blend_dst, blend_op);
}

void *smbita_gxm_stage_atlas_create(const void *pixels, unsigned width, unsigned height, unsigned levels) {
    if (!levels) return gxm_tex_create(pixels, (int)width, (int)height, GX_CLAMP, GX_CLAMP, 0);
    if (!gxm.ready || levels != 4) return NULL;
    size_t bytes = smbita_rgb565_mip_prefix_bytes(width, height, levels);
    size_t offset;
    void *data = tex_heap_alloc(bytes, &offset);
    if (!data) return NULL;
    GxmTexture *tex = calloc(1, sizeof *tex);
    if (!tex) {
        tex_heap_free_now(data);
        return NULL;
    }
    memcpy(data, pixels, bytes);
    int rc = sceGxmTextureInitLinear(&tex->gxm_tex, data, SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB,
                                     width, height, levels);
    if (rc < 0) {
        free(tex);
        tex_heap_free_now(data);
        return NULL;
    }
    sceGxmTextureSetUAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&tex->gxm_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetMinFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMipFilter(&tex->gxm_tex, SCE_GXM_TEXTURE_MIP_FILTER_ENABLED);
    tex->data = data;
    tex->offset = offset;
    tex->bytes = bytes;
    tex->w = width;
    tex->h = height;
    tex->mips = levels;
    tex->fmt = SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB;
    tex->min_alpha = 255;
    tex->revision = 1;
    tex->next = gxm.textures;
    gxm.textures = tex;
    gxm.tex_bytes += bytes;
    return tex;
}

void smbita_gxm_stage_atlas_destroy(void *texture) {
    gxm_tex_destroy(texture);
}

int smbita_gxm_draw_material_batch(GxDrawCall *draw, void *const *handles,
                                  unsigned count, int cull) {
    if (!gxm.ready || material_shader_unavailable || background.active || stage_probe.active ||
        diagnostic.trace_current || !gxm.depth_cmp || !gxm.depth_upd ||
        count < 2 || count > 7 || !draw->dc->mode[0] || draw->dc->mode[1] ||
        draw->tc->misc[0] != 1 || draw->tc->misc[1]) return 0;
    GxVertKey vert;
    GxFragKey frag;
    uint8_t texcoords = smbita_cg_make_frag_key(draw, &frag);
    if (texcoords != 1 || frag.st[0].ord_map != 1 || frag.st[0].ord_tc != 0 ||
        frag.tc_proj_mask) return 0;

    GxmTexture *textures[8] = {0};
    for (unsigned i = 0; i < count; ++i) {
        GxmTexture *texture = handles[i];
        if (!texture || texture->min_alpha != 255) return 0;
        textures[i + 1] = texture;
    }
    frag.iord[0][0] = count;
    frag.tex_valid = (uint8_t)((2u << count) - 2u);
    smbita_cg_make_vert_key(draw, texcoords, &vert);
    vert.depth_clamp |= SMBITA_VERTEX_MATERIAL;
    VertEntry *ve = get_vert_prog(&vert);
    FragEntry *fe = get_frag_prog(&frag);
    if (!ve || !fe || fe->tex_mask != frag.tex_valid) {
        material_shader_unavailable = 1;
        return 0;
    }
    SceGxmFragmentProgram *fp = get_blended_frag(fe, ve, gxm.blend_key);
    if (!fp) return 0;
    if (gear_scope) gear_drain();
    ensure_scene(0);
    if (!gxm.in_scene) return 0;
    flush_batch();
    int previous_cull = gxm.cull_mode;
    gxm_cull(cull);
    unsigned errors = gxm.errors;
    submit_draw(ve, fe, fp, draw->dc, draw->tc, textures, GXD_TRIANGLES, 0,
                draw->verts, NULL, (unsigned)draw->nverts, (UniformTags){0});
    gxm_cull(previous_cull);
    if (gxm.errors != errors) return 0;
    ++gxm.prof_static_hits;
    gxm.prof_static_vertices += (unsigned)draw->nverts;
    gxm.cur_fverts += (unsigned)draw->nverts;
    if (background.enabled && background.whole_scene && background.phase == BG_LOW) ++background.low_draws;
    else ++native_3d_draws;
    return 1;
}

int smbita_gxm_draw_stage_atlas(GxDrawCall *draw, GxDrawConsts *constants,
                                void *texture, int cull, int atlas_addressing) {
    if (!gxm.ready || !texture || background.active ||
        diagnostic.trace_current || !gxm.depth_cmp || !gxm.depth_upd) return 0;
    if (atlas_addressing) constants->tg2[3] = SMBITA_DRAW_ATLAS_ADDRESSING;
    GxVertKey vert;
    GxFragKey frag;
    uint8_t texcoords = smbita_cg_make_frag_key(draw, &frag);
    smbita_cg_make_vert_key(draw, texcoords, &vert);
    VertEntry *ve = get_vert_prog(&vert);
    FragEntry *fe = get_frag_prog(&frag);
    if (!ve || !fe) return 0;
    SceGxmFragmentProgram *fp = get_blended_frag(fe, ve, 0);
    if (!fp) return 0;
    if (gear_scope) gear_drain();
    ensure_scene(0);
    if (!gxm.in_scene) return 0;

    flush_batch();
    int previous_cull = gxm.cull_mode;
    gxm_cull(cull);
    GxmTexture *textures[8] = {texture};
    unsigned errors = gxm.errors;
    submit_draw(ve, fe, fp, constants, draw->tc, textures, GXD_TRIANGLES, 0,
                draw->verts, NULL, (unsigned)draw->nverts, (UniformTags){0});
    gxm_cull(previous_cull);
    gxm.prof_static_hits++;
    gxm.prof_static_vertices += (unsigned)draw->nverts;
    gxm.cur_fverts += (unsigned)draw->nverts;
    if (background.enabled && background.whole_scene && background.phase == BG_LOW) ++background.low_draws;
    else ++native_3d_draws;
    return gxm.errors == errors;
}

static uint64_t gxm_copy_tex(void **handle, int x, int y, int w, int h, int dw, int dh, int cf) {
    if (gear_scope) gear_drain();
    /* Avoid mid-frame sceGxm scene splits that cause white flashes / 4.5 ms stalls;
     * returning 0 lets gx_core fall back cleanly without disturbing the active scene. */
    (void)handle; (void)x; (void)y; (void)w; (void)h; (void)dw; (void)dh; (void)cf;
    return 0;
}

/* Exact capability for the core's owned blank-capture fallback cache. */
int smbita_gxm_readback_unavailable(void) { return 1; }
unsigned smbita_whale_capture_skip(void) {
    return smbita_gxm_readback_unavailable() ? whale_capture_skip : 0;
}

unsigned smbita_park_stage_profile_frame(void) {
    return !rt_enabled && stage_probe.stage_id == 228 && gxm.prof_frames % 30u == 14u ? gxm.prof_frames + 1 : 0;
}
/* The stability test keeps the format coverage from the last played build. */
int smbita_gxm_expanded_efb_formats(void) { return 1; }
unsigned smbita_gxm_texture_revision(void *handle) {
    return handle ? ((const GxmTexture *)handle)->revision : 0;
}

float *smbita_gxm_stream_reserve(unsigned count) {
    if(rt_enabled || !SMBITA_DIRECT_STREAM_ENABLED || !gxm.ready || !gxm.in_scene || !gxm.dyn_vbo.ptr || !count || count>DYN_VERTS_PER_SLOT ||
       gxm.dyn_vert_pos>DYN_VERTS_PER_SLOT-count) return NULL;
    flush_batch();
    float *result=(float *)((uint8_t *)gxm.dyn_vbo.ptr+
        ((size_t)gxm.ring_slot*DYN_VERTS_PER_SLOT+gxm.dyn_vert_pos)*64u);
    gxm.dyn_vert_pos+=count;
    return result;
}

static int gxm_copy_tex_result(uint64_t ticket, void *raw, void *conv, int wait) {
    (void)conv;
    if (wait < 0) return -1;
    if (wait == 0) return 0;
    if (raw) memset(raw, 0, gxm.copy_sizes[ticket & 7u]);
    return 1;
}

static int gxm_read_pixels(int x, int y, int w, int h, int z, void *out) {
    if (gear_scope) gear_drain();
    (void)x; (void)y; (void)w; (void)h; (void)z; (void)out;
    return 0;
}

static int gxm_read_pixels_box(int x, int y, int w, int h, int dw, int dh, void *out) {
    if (gear_scope) gear_drain();
    (void)x; (void)y; (void)w; (void)h; (void)dw; (void)dh; (void)out;
    return 0;
}

static int gxm_read_frame(unsigned char **rgb, int *w, int *h) { (void)rgb; (void)w; (void)h; return 0; }
static int gxm_capture(void) { return 0; }
static void gxm_restore(float b) { (void)b; }
static void gxm_begin_frame(void) { ensure_scene(0); }
static void gxm_resize(int w, int h) { (void)w; (void)h; }
static void gxm_vsync(int on) { gxm.vsync = on ? 1 : 0; }

/* The menu asks after the new frame's clear has already opened a scene.
 * Finish at the next normal EndScene boundary before releasing stage assets. */
int smbita_gxm_dev_stage_barrier(void) {
    if (!gxm.ready) return -1;
    native_packets_enabled=0;
    if (!dev_stage_barrier) {
        dev_stage_barrier=1;
        return 0;
    }
    if (dev_stage_barrier==1) return 0;
    int result=dev_stage_barrier==2?1:-1;
    dev_stage_barrier=0;
    return result;
}

static void reset_static_geometry(void) {
    gxm.static_vbo_pos=0;
    gxm.static_vbo_full=0;
    ++gxm.static_vbo_generation;
    memset(gxm.static_bounds,0,sizeof gxm.static_bounds);
}

static void finish_dev_stage_barrier(int rendered,int queued) {
    if (dev_stage_barrier!=1) return;
    smbita_frame_log_submit("GXM stage_barrier event=wait",28);
    smbita_frame_log_wake_writer();
    if (rendered<0 || queued<0) {
        dev_stage_barrier=-1;
        return;
    }
    uint64_t started=smbita_load_prof_start();
    sceGxmFinish(gxm.ctx);
    int rc=sceGxmDisplayQueueFinish();
    smbita_load_prof_end(LOAD_VBO_WAIT,started);
    if (rc<0) {
        gxm_fail("Stage barrier display drain",rc);
        dev_stage_barrier=-1;
        return;
    }
    /* Only completed frames could still refer to any of these buffers. */
    for (unsigned i=0;i<DEFER_RING;++i) flush_deferred_frees(i);
    reset_static_geometry();
    gxm.has_last_sh=0;
    dev_stage_barrier=2;
    smbita_frame_log_submit("GXM stage_barrier event=drained",31);
    smbita_frame_log_wake_writer();
}

static void gxm_present(void) {
    if (gear_scope) gear_drain();
    if (!gxm.ready) return;
    flush_batch();
    ensure_scene(0);
    if (background.enabled && background.phase != BG_FINAL)
        background_finish(background.phase == BG_LOW);
    uint64_t t_sw0 = sceKernelGetSystemTimeWide();
    const unsigned frame = gxm.prof_frames + 1u;
    if (whale_probe_count) whale_probe_flush(frame);
    SceGxmNotification notify = { gxm.fragment_notify ? gxm.fragment_notify + gxm.ring_slot : NULL, frame };
    int rc = sceGxmEndScene(gxm.ctx, NULL, gxm.fragment_notify ? &notify : NULL);
    const int ended=rc;
    if (rc < 0) gxm_fail("EndScene", rc);
    gxm.ring_frame[gxm.ring_slot] = rc >= 0 ? frame : 0;
    if (rc < 0) sceGxmFinish(gxm.ctx);
    gxm.in_scene = 0;
    uint64_t t_queue = !smbita_load_prof_disabled &&
        (diagnostic.mode != DIAG_OFF || smbita_load_prof_enabled) ? sceKernelGetSystemTimeWide() : 0;

    unsigned oldest = atomic_load_explicit(&display_callback_frame, memory_order_acquire) + 1u;
    /* Sample the oldest unfinished display callback and GPU completion without
     * waiting on either. The sample is only used when the producer stalls. */
    int has_backlog = gxm.fragment_notify && frame - oldest >= FB_COUNT - 1u;
    int gpu_pending = has_backlog &&
        (int32_t)(gxm.fragment_notify[(oldest - 1u) % DYN_RING_SLOTS] - oldest) < 0;
    has_backlog = has_backlog &&
        oldest == atomic_load_explicit(&display_callback_frame, memory_order_acquire) + 1u;
    DisplayCbData cb = { gxm.fb_mem[gxm.fb_back].ptr, frame };
    rc = sceGxmDisplayQueueAddEntry(gxm.fb_sync[gxm.fb_front], gxm.fb_sync[gxm.fb_back], &cb);
    if (rc < 0) gxm_fail("DisplayQueueAddEntry", rc);
    if (t_queue) {
        uint64_t queue_us = sceKernelGetSystemTimeWide() - t_queue;
        if (queue_us >= 1000) {
            ++gxm.queue_stalls;
            gxm.queue_tested += has_backlog;
            gxm.queue_gpu_pending += has_backlog && gpu_pending;
        }
        diagnostic.end_scene_us += t_queue - t_sw0;
        diagnostic.display_queue_us += queue_us;
        if (smbita_load_prof_enabled) {
            smbita_load_prof_add(LOAD_GXM_END, t_queue - t_sw0);
            smbita_load_prof_add(LOAD_DISPLAY_QUEUE, queue_us);
        }
    }
    gxm.fb_front = gxm.fb_back;
    gxm.fb_back = (gxm.fb_back + 1u) % FB_COUNT;
    gxm.ring_slot = (gxm.ring_slot + 1u) % DYN_RING_SLOTS;
    gxm.dyn_vert_pos = 0;
    gxm.frame_open = 0;
    background.phase = background.whole_scene ? BG_LOW : BG_PREFIX;
    background.used = 0; background.active = 0;
    flush_deferred_frees((gxm.prof_frames + 1u) % DEFER_RING);
    gxm.prof_swap_us += sceKernelGetSystemTimeWide() - t_sw0;

    /* The current scene can still reference cached vertices. Finish only
     * after submission before letting the next frame write into that memory. */
    if (gxm.static_vbo_full && rc >= 0 && (!rt_enabled || rt_present_drains_static)) {
        uint64_t started = smbita_load_prof_start();
        sceGxmFinish(gxm.ctx);
        smbita_load_prof_end(LOAD_VBO_WAIT, started);
        reset_static_geometry();
    }
    finish_dev_stage_barrier(ended,rc);

    /* QA can hold the display for a host screenshot or dump the guest framebuffer. */
    {
        static int qd_init = 0, qd_n = 0, qd_hold = 0;
        static unsigned qd_frames[32];
        if (!qd_init) {
            qd_init = 1;
            FILE *qf = fopen(SMBITA_DATA_DIR "/qa_present.txt", "r");
            if (qf) qd_hold = 1;
            else qf = fopen(SMBITA_DATA_DIR "/qa_dump.txt", "r");
            if (qf) {
                while (qd_n < 32 && fscanf(qf, "%u", &qd_frames[qd_n]) == 1) ++qd_n;
                fclose(qf);
            }
        }
        for (int qi = 0; qi < qd_n; ++qi) {
            if (qd_frames[qi] == gxm.prof_frames) {
                sceGxmFinish(gxm.ctx);
                char p[256];
                if (qd_hold) {
                    sceGxmDisplayQueueFinish();
                    sceDisplayWaitVblankStart();
                    snprintf(p, sizeof p, SMBITA_DATA_DIR "/qa_frame_%04u.ready", gxm.prof_frames);
                    FILE *marker = fopen(p, "w");
                    if (marker) {
                        fclose(marker);
                        sceKernelDelayThread(2500000);
                    }
                    break;
                }
                snprintf(p, sizeof p, SMBITA_DATA_DIR "/qa_frame_%04u.ppm", gxm.prof_frames);
                FILE *pf = fopen(p, "wb");
                if (pf) {
                    fprintf(pf, "P6\n%u %u\n255\n", FB_W, FB_H);
                    const uint32_t *fb = (const uint32_t *)gxm.fb_mem[gxm.fb_front].ptr;
                    uint8_t row[FB_W * 3];
                    for (unsigned y = 0; y < FB_H; ++y) {
                        const uint32_t *src = fb + (size_t)y * FB_STRIDE;
                        for (unsigned x = 0; x < FB_W; ++x) {
                            uint32_t c = src[x];
                            row[x * 3 + 0] = (uint8_t)(c & 255u);
                            row[x * 3 + 1] = (uint8_t)((c >> 8) & 255u);
                            row[x * 3 + 2] = (uint8_t)((c >> 16) & 255u);
                        }
                        fwrite(row, 1, sizeof row, pf);
                    }
                    fclose(pf);
                }
                break;
            }
        }
    }

    if (gxm.cur_fverts > gxm.prof_max_fverts) gxm.prof_max_fverts = gxm.cur_fverts;
    gxm.cur_fverts = 0;
    ++gxm.prof_frames;
    alpha_memo.valid = 0;
    if (diagnostic.mode != DIAG_OFF) {
        diagnostic.draw_3d = 0;
        if (diagnostic.trace_current && diagnostic.log) fflush(diagnostic.log);
        diagnostic.trace_current = 0;
        for (unsigned i = 0; i < diagnostic.trace_count; ++i) {
            if (diagnostic.trace_frames[i] == gxm.prof_frames) diagnostic.trace_current = 1;
        }
    }
    alpha_audit_end_frame();
    /* Sample per-draw timers on 1 out of 30 frames to avoid ~3000 syscalls/frame. */
    if (!rt_enabled) g_smbita_prof_sample = smbita_load_prof_enabled >= 2 && (gxm.prof_frames % 30u) == 29u;
    const uint64_t frame_time = sceKernelGetSystemTimeWide();
    rt_before_present_log(frame_time, frame_time - t_sw0);
    if (smbita_load_prof_enabled) smbita_load_prof_frame(gxm.prof_frames, frame_time);
    if (!smbita_load_prof_disabled && (gxm.prof_frames % 30u) == 0u &&
        (smbita_load_prof_enabled || diagnostic.trace_current ||
         (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
         (stage_probe.enabled && !stage_probe.live))) {
        char packet_line[192];
        int packet_length=snprintf(packet_line,sizeof packet_line,
            "GXM packets frame=%u enabled=%d hits=%u misses=%u fragment_blobs=%u zgx=%u/%u/%u mzgx=%u/%u",
            gxm.prof_frames,native_packets_enabled,native_packet_hits,native_packet_misses,native_packet_blobs,
            zgx.hits,zgx.misses,zgx.map_hits,zgx.model_hits,zgx.draws_merged);
        if(packet_length>0 && (size_t)packet_length<sizeof packet_line)
            smbita_frame_log_submit(packet_line,(size_t)packet_length);
        native_packet_hits=native_packet_misses=native_packet_blobs=0;
        zgx.hits=zgx.misses=zgx.map_hits=zgx.model_hits=zgx.draws_merged=0;
        uint64_t now = frame_time;
        double ms_tot = gxm.prof_last_us ? (double)(now - gxm.prof_last_us) / (30.0 * 1000.0) : 0.0;
        double ms_sw = (double)gxm.prof_swap_us / (30.0 * 1000.0);
        double ms_cpu = ms_tot > ms_sw ? (ms_tot - ms_sw) : 0.0;
        double ms_pacing=smbita_load_prof_pacing_us()/30000.0;
        double ms_fl = (double)gxm.prof_flush_us / 1000.0;
        double ms_dr = (double)gxm.prof_draw_us / 1000.0;
        double ms_cp = (double)gxm.prof_copy_us / (30.0 * 1000.0);
        double ms_gxc = rt_enabled ? 0 : (double)g_smbita_prof_gxc_us / 1000.0;
        double ms_dl = rt_enabled ? 0 : (double)g_smbita_prof_dl_us / 1000.0;
        double ms_au = rt_enabled ? 0 : (double)g_smbita_prof_au_us / (30.0 * 1000.0);
        double ms_tv = rt_enabled ? 0 : (double)g_smbita_prof_tev_us / 1000.0;
        gxm.prof_last_us = now;
        char row[SMBITA_FRAME_LOG_ROW - 32];
        int length = snprintf(row, sizeof row, "GXM frame=%u tot=%.2f cpu=%.2f sw=%.2f tv=%.2f cp=%.2f fl=%.2f dr=%.2f gxc=%.2f dl=%.2f au=%.2f draws=%.1f sh=%u/%u svbo=%.1f/%.1f rd=%u maxv=%u au_s=%u/%u/%u err=%u cpu_active=%.2f pace=%.2f",
                gxm.prof_frames, ms_tot, ms_cpu, ms_sw, ms_tv, ms_cp, ms_fl, ms_dr, ms_gxc, ms_dl, ms_au,
                gxm.prof_draws / 30.0, gxm.vcache_count, gxm.fcache_count,
                gxm.prof_static_hits / 30.0, gxm.prof_dyn_hits / 30.0,
                gxm.prof_reads, gxm.prof_max_fverts,
                audio_underrun_count(), audio_dropped_ticks_count(), audio_qdropped_count(), gxm.errors,
                ms_cpu>ms_pacing?ms_cpu-ms_pacing:0.0,ms_pacing);
        if (length > 0 && length < (int)sizeof row && diagnostic.mode != DIAG_OFF) {
            int added = snprintf(row + length, sizeof row - (size_t)length,
                    " diag=%s end=%.2f queue=%.2f skipped=%.1f tex_mib=%.2f vbo_generation=%u static_vbo_kib=%u static_vbo_full=%u pb_mib=%u gpu_probe=%u queue_stalls=%u queue_tested=%u queue_gpu_pending=%u display_errors=%u",
                    diagnostic_modes[diagnostic.mode], diagnostic.end_scene_us / 30000.0, diagnostic.display_queue_us / 30000.0,
                    diagnostic.dropped / 30.0, gxm.tex_bytes / 1048576.0, gxm.static_vbo_generation,
                    (unsigned)(gxm.static_vbo_pos / 1024u), gxm.static_vbo_full,
                    gxm.parameter_mib, gxm.fragment_notify != NULL, gxm.queue_stalls,
                    gxm.queue_tested, gxm.queue_gpu_pending, atomic_load_explicit(&display_set_errors, memory_order_relaxed));
            length = added < 0 ? 0 : length + added;
        }
        if (rt_enabled && length > 0 && length < (int)sizeof row)
            length += (int)rt_format_metrics(row + length, sizeof row - (size_t)length);
        if (length > 0 && length < (int)sizeof row) {
            int added = snprintf(row + length, sizeof row - (size_t)length,
                " batches_saved=%u gx_state_skips=%u bounds_cull=%u/%u/%u bg_res=%ux%u bg_low=%u/%u/%u/%u bg_cpu=%.2f scene_res=%ux%u",
                gxm.prof_batch_saved, !rt_enabled && &g_smbita_gx_state_skips ? g_smbita_gx_state_skips : 0,
                gxm.prof_bounds_culled, gxm.prof_bounds_tested, gxm.prof_bounds_vertices,
                background.enabled ? background.width : FB_W, background.enabled ? background.height : FB_H,
                background.passes, background.low_draws, background.fallbacks, background.copies,
                background.cpu_us / 30000.0,
                background.enabled && background.whole_scene ? background.width : FB_W,
                background.enabled && background.whole_scene ? background.height : FB_H);
            length = added < 0 ? 0 : length + added;
        }
        if (!rt_enabled && length > 0 && length < (int)sizeof row) {
            int added = snprintf(row + length, sizeof row - (size_t)length,
                " uniform_fast=%u uniform_api=%u material_packets=%u matrix_reused=%u early_culled=%u shader_reuse=%u/%u/%u shared_ubo=%d/%d/%u/%u/%u stream_direct=%u/%u ui_fast=%u safe_scene_draws=%u material_plan=%u/%u/%u tex_ready=%u/%u/%u particles=%u/%u native_draws=%u/%u low_ui=%u particle_detail=%u/%llu/%u/%u/%u/%u",
                uniform_fast_uploads, uniform_api_uploads,
                &g_smbita_material_packets ? g_smbita_material_packets : 0,
                &g_smbita_matrix_reused ? g_smbita_matrix_reused : 0,
                &g_smbita_early_culled ? g_smbita_early_culled : 0,
                gxm.prof_shader_reused, gxm.prof_shader_uniform_reused, gxm.prof_shader_lookups,
                shared_vertex_enabled,shared_fragment_enabled,shared_uploads,shared_reused,shared_bytes,
                gxm.prof_stream_draws,gxm.prof_stream_vertices,
                &g_smbita_ui_fast_builds ? g_smbita_ui_fast_builds : 0,safe_scene_draws,
                &smbita_material_cache_hits?smbita_material_cache_hits:0,
                &smbita_material_cache_misses?smbita_material_cache_misses:0,
                &smbita_material_cache_fallbacks?smbita_material_cache_fallbacks:0,
                smbita_texture_cache_hits,smbita_texture_cache_misses,smbita_texture_cache_bytes,
                particle_prepared,particle_fallback,native_3d_draws,native_ui_draws,reduced_ui_draws,
                particle_saved,(unsigned long long)particle_prepare_us,particle_rejections[PARTICLE_PIPELINE],
                particle_rejections[PARTICLE_GEOMETRY],particle_rejections[PARTICLE_TEXGEN],particle_rejections[PARTICLE_LIGHTING]);
            length = added < 0 ? 0 : length + added;
        }
        if (!rt_enabled && length > 0 && length < (int)sizeof row && g_smbita_scene_stats) {
            const unsigned *s=g_smbita_scene_stats;
            int added=snprintf(row+length,sizeof row-(size_t)length,
                " scene_cpu=%u/%u/%u/%u/%u/%u/%u/%u/%u/%u",
                s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8],s[9]);
            length=added<0?0:length+added;
        }
        if (!rt_enabled && length > 0 && length < (int)sizeof row && &g_smbita_detail_lods &&
            &g_smbita_detail_small && &g_smbita_detail_transforms && &g_smbita_join_saved) {
            int added = snprintf(row + length, sizeof row - (size_t)length,
                " detail_lod=%u bg_small=%u bg_xform_hit=%u shape_joins=%u face_pairs=%u draw_timing=%u alpha_memo=%u",
                g_smbita_detail_lods, g_smbita_detail_small, g_smbita_detail_transforms, g_smbita_join_saved,
                &g_smbita_face_pairs ? g_smbita_face_pairs : 0, smbita_load_prof_enabled >= 2, alpha_memo_hits);
            length = added < 0 ? 0 : length + added;
            g_smbita_detail_lods = g_smbita_detail_small = g_smbita_detail_transforms = g_smbita_join_saved = 0;
        }
        if (!rt_enabled && length > 0 && length < (int)sizeof row) {
            unsigned world_vertices[2]={0};
            if (smbita_world_resident_vertices) smbita_world_resident_vertices(world_vertices);
            int added = snprintf(row + length, sizeof row - (size_t)length,
                " pack_bytes=%u parallel_placements=%u prim_trimmed=%u prim_skipped=%u world_draws=%u/%u/%u town_shapes=%u/%u world_vertices=%u/%u",
                smbita_game_data_bytes ? smbita_game_data_bytes() : 0,
                &smbita_render_job_hits ? smbita_render_job_hits : 0,gxm.prof_primitive_trimmed,gxm.prof_primitive_skipped,
                smbita_world_stats?smbita_world_stats[0]:0, smbita_world_stats?smbita_world_stats[1]:0,
                smbita_world_stats?smbita_world_stats[2]:0, smbita_town_stats?smbita_town_stats[0]:0,
                smbita_town_stats?smbita_town_stats[1]:0,world_vertices[0],world_vertices[1]);
            if (smbita_world_stats) memset(smbita_world_stats,0,sizeof(unsigned)*3);
            if (&smbita_render_job_hits) smbita_render_job_hits=0;
            if (smbita_town_stats) memset(smbita_town_stats,0,sizeof(unsigned)*2);
            length = added < 0 ? 0 : length + added;
        }
        if (length > 0 && length < (int)sizeof row) {
            if (frame_time) length += (int)smbita_load_prof_format(row + length, sizeof row - (size_t)length);
            if (stage_probe.enabled) {
                const char *pass = stage_probe.whole_window ? stage_probe.passes[stage_probe.pass].name : "outside";
                int added = snprintf(row + length, sizeof row - (size_t)length,
                    " stage_id=%d stage_pass=%s stage_draws=%u alpha_elided=%u alpha_kept=%u blend_elided=%u alpha_zero=%u alpha_white=%u alpha_fast=%u alpha_audit=%u",
                    stage_probe.stage_id, pass, stage_probe.draws, stage_probe.alpha_elided, stage_probe.alpha_kept, stage_probe.blend_elided,
                    stage_probe.alpha_zero,stage_probe.alpha_white,stage_probe.alpha_fast,alpha_audit.window_rows);
                length = added >= 0 ? length + added : 0;
            }
            if (length > 0 && length < (int)sizeof row) smbita_frame_log_submit(row, (size_t)length);
        }
        smbita_render_prof_flush(gxm.prof_frames);
    }
    if ((gxm.prof_frames % 30u) == 0u) {
        if (!rt_enabled && &g_smbita_face_pairs) g_smbita_face_pairs = 0;
        gear_report();
        platform_report();
        retained_report();
        unsigned quality_mask = smbita_scene_quality_mask();
        if (quality_mask & SMBITA_CHEAP_LIQUID) {
            char line[96];
            int n = snprintf(line, sizeof line, "GXM distant_liquid frame=%u draws=%u water_materials=%u",
                             gxm.prof_frames, cheap_liquid_draws, simple_water_materials);
            if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
        }
        cheap_liquid_draws = 0;
        simple_water_materials = 0;
        if ((quality_mask & SMBITA_BACKDROP_FLAGS) && smbita_backdrop_stats) {
            char line[128];
            int n = snprintf(line, sizeof line, "GXM scenery frame=%u mesh=%u layers=%u merged=%u hidden=%u",
                             gxm.prof_frames, smbita_backdrop_stats[0], smbita_backdrop_stats[1],
                             smbita_backdrop_stats[2], smbita_backdrop_stats[3]);
            if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
            memset(smbita_backdrop_stats, 0, sizeof(unsigned) * 4);
        }
        if (quality_mask && smbita_material_batch_stats) {
            char line[112];
            int n = snprintf(line, sizeof line, "GXM scene_quality frame=%u mask=%u merges=%u/%u/%u",
                             gxm.prof_frames, quality_mask, smbita_material_batch_stats[0],
                             smbita_material_batch_stats[1], smbita_material_batch_stats[2]);
            if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
            memset(smbita_material_batch_stats, 0, sizeof(unsigned) * 3);
        }
        if (!rt_enabled && smbita_prepared_gma_stage && &smbita_prepared_gma_hits && smbita_prepared_gma_hits) {
            char line[96];
            int n = snprintf(line, sizeof line, "GXM prepared_material frame=%u shapes=%u",
                             gxm.prof_frames, smbita_prepared_gma_hits);
            if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
            smbita_prepared_gma_hits = 0;
        }
        alpha_memo_hits = 0;
        if (stage_probe.enabled) stage_probe_next_window();
        alpha_audit.window_rows=0;
        diagnostic.end_scene_us = diagnostic.display_queue_us = 0;
        gxm.queue_stalls = gxm.queue_tested = gxm.queue_gpu_pending = 0;
        diagnostic.dropped = 0;
        gxm.prof_primitive_trimmed = gxm.prof_primitive_skipped = 0;
        gxm.prof_draws = 0; gxm.prof_vcomp = 0; gxm.prof_fcomp = 0; gxm.prof_reads = 0;
        gxm.prof_max_fverts = 0; gxm.prof_static_hits = 0; gxm.prof_dyn_hits = 0;
        gxm.prof_static_vertices=gxm.prof_dynamic_vertices=0;
        gxm.prof_stream_draws=gxm.prof_stream_vertices=0;
        safe_scene_draws=0;
        if(!rt_enabled && &smbita_material_cache_hits)smbita_material_cache_hits=0;
        if(!rt_enabled && &smbita_material_cache_misses)smbita_material_cache_misses=0;
        if(!rt_enabled && &smbita_material_cache_fallbacks)smbita_material_cache_fallbacks=0;
        if (!rt_enabled) smbita_texture_cache_hits=smbita_texture_cache_misses=0;
        particle_prepared=particle_fallback=native_3d_draws=native_ui_draws=reduced_ui_draws=0;
        if(!rt_enabled && g_smbita_scene_stats)memset(g_smbita_scene_stats,0,10*sizeof(unsigned));
        memset(particle_rejections,0,sizeof particle_rejections);particle_saved=0;particle_prepare_us=0;
        gxm.prof_static_submits=gxm.prof_dynamic_submits=0;
        gxm.prof_static_submit_vertices=gxm.prof_dynamic_submit_vertices=0;
        shared_uploads=shared_reused=shared_bytes=0;
        gxm.prof_swap_us = 0; gxm.prof_draw_us = 0; gxm.prof_flush_us = 0; gxm.prof_copy_us = 0;
        gxm.prof_batch_saved = 0;
        gxm.prof_shader_reused = gxm.prof_shader_uniform_reused = gxm.prof_shader_lookups = 0;
        gxm.prof_bounds_tested = gxm.prof_bounds_culled = gxm.prof_bounds_vertices = 0;
        background.passes = background.low_draws = background.fallbacks = background.copies = 0;
        background.cpu_us = 0;
        uniform_fast_uploads = uniform_api_uploads = 0;
        if (!rt_enabled) {
            g_smbita_prof_gxc_us = g_smbita_prof_dl_us = g_smbita_prof_au_us = g_smbita_prof_tev_us = 0;
        }
    }
}

static void gxm_shutdown(void) {
    gear_shutdown();
    if (!rt_enabled && smbita_backdrop_shutdown) smbita_backdrop_shutdown();
    if (!rt_enabled && smbita_world_atlas_stop) smbita_world_atlas_stop();
    if (gxm.in_scene) flush_batch();
    smbita_frame_log_stop();
    if (diagnostic.log) { fclose(diagnostic.log); diagnostic.log = NULL; }
    if (gxm.ctx) {
        if (gxm.in_scene) { sceGxmEndScene(gxm.ctx, NULL, NULL); gxm.in_scene = 0; }
        sceGxmFinish(gxm.ctx);
        sceGxmDisplayQueueFinish();
    }
    while (gxm.textures) gxm_tex_destroy(gxm.textures);
    for (unsigned i = 0; i < DEFER_RING; ++i) flush_deferred_frees(i);
    shark_end();
    minimap_cache_free();
    if (gxm.patcher) { sceGxmShaderPatcherDestroy(gxm.patcher); gxm.patcher = NULL; }
    background_shutdown();
    if (gxm.rt) { sceGxmDestroyRenderTarget(gxm.rt); gxm.rt = NULL; }
    for (unsigned i = 0; i < FB_COUNT; ++i) {
        if (gxm.fb_sync[i]) { sceGxmSyncObjectDestroy(gxm.fb_sync[i]); gxm.fb_sync[i] = NULL; }
        gpu_free(&gxm.fb_mem[i]);
    }
    gpu_free(&gxm.depth_mem);
    if (gxm.ctx) { sceGxmDestroyContext(gxm.ctx); gxm.ctx = NULL; }
    free(gxm.ctx_host_mem); gxm.ctx_host_mem = NULL;
    gpu_free(&gxm.vdm_ring); gpu_free(&gxm.vtx_ring); gpu_free(&gxm.frag_ring); gpu_free(&gxm.usse_ring);
    gpu_free(&gxm.patch_buf); gpu_free(&gxm.patch_vusse); gpu_free(&gxm.patch_fusse);
    gpu_free(&gxm.quad_ndc_vbo); gpu_free(&gxm.dyn_vbo); gpu_free(&gxm.dyn_rect);
    for (unsigned i = 0; i < DYN_RING_SLOTS; ++i) {
        gpu_free(&gxm.shared_pool[i]);
        while (gxm.overflow[i]) {
            OverflowVertices *old = gxm.overflow[i];
            gxm.overflow[i] = old->next;
            gpu_free(&old->memory);
            free(old);
        }
    }
    gpu_free(&platform_geometry); gpu_free(&gxm.static_vbo); gpu_free(&gxm.idx_linear); gpu_free(&gxm.idx_quad); gpu_free(&gxm.tex_heap);
    sceGxmTerminate();
    gxm_dump_runtime_errors(gxm.report);
    gxm.ready = 0;
}

#include "gx_gxm_thread.inc"
