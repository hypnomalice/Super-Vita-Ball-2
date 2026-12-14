#ifndef SMBITA_GXM_INTERNAL_H
#define SMBITA_GXM_INTERNAL_H

#include "gx_gpu.h"
#include "gx_alpha.h"
#include "gx_texture_mips.h"
#include "gx_bounds.h"
#include "gx_render_policy.h"
#include "gx_texture_cache.h"
#include "gx_particle_batch.h"
#include "gx_scene_quality.h"
#include "gx_cg_gen.h"
#include "gx_vitagl.h"
#include "gx_uniform_plan.h"
#include "vita_config.h"
#include "vita_load_prof.h"
#include "vita_render_jobs.h"
#include "vita_disc_preload.h"

#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <vitashark.h>

#include <malloc.h>
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#define VERT_CACHE_CAP 256u
#define FRAG_CACHE_CAP 512u
#define BLEND_VARIANTS_CAP 64u
#define BLEND_KEY_NO_COLOR_WRITES (1u << 31)
#define DEFER_FREE_CAP 256u
#define DEFER_RING 8u
#define SHARED_POOL_BYTES (1024u * 1024u)

typedef enum {
    DIAG_OFF, DIAG_BASELINE, DIAG_LINEAR32, DIAG_SWIZZLED32,
    DIAG_NO_ALPHA_TEST, DIAG_HALF_3D, DIAG_SOLID_3D, DIAG_MENU_BACKGROUND, DIAG_NO_MENU_DIM
} GxmDiagnosticMode;

typedef struct {
    GxmDiagnosticMode mode;
    FILE *log;
    unsigned trace_frames[8], trace_count, pass, draw_3d, dropped;
    unsigned stage_trace, stage_trace_frames;
    int trace_current;
    int mask_menu_dim_color;
    uint64_t end_scene_us, display_queue_us;
} GxmDiagnosticState;

enum { STAGE_RENDER_NORMAL, STAGE_RENDER_ALPHA_OFF, STAGE_RENDER_SOLID, STAGE_RENDER_SAFE_ALPHA };
enum { BG_PREFIX, BG_LOW, BG_FINAL };
enum { SCENE_720, SCENE_640, SCENE_544, SCENE_TIERS };
enum { SMBITA_DIRECT_STREAM_ENABLED = 0 };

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

typedef struct TexBlock {
    size_t offset;
    size_t size;
    int used;
    struct TexBlock *next;
} TexBlock;

typedef struct GxmTexture {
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
    SceGxmRenderTarget *rt;
    SceGxmColorSurface surf;
    uint8_t rt_sampler_pending, rt_wrap_known, rt_filter_state, rt_async_handle;
    SceGxmTextureAddrMode rt_wrap_u, rt_wrap_v;
    atomic_bool rt_upload_pending;
    struct GxmTexture *next;
} GxmTexture;

typedef struct { UniformPlan plan; unsigned words, frame, a, b; void *buffer; } SharedUniforms;
typedef struct { unsigned projection, lighting, fog; } UniformTags;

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

typedef struct {
    FILE *report;
    int ready;
    int in_scene;
    int frame_open;
    int vsync;
    atomic_uint errors;
    unsigned draws;
    uint64_t tex_bytes;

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

    SceGxmShaderPatcher *patcher;
    GpuMem patch_buf, patch_vusse, patch_fusse;
    size_t patch_buf_pos, patch_vusse_pos, patch_fusse_pos;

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

    GpuMem tex_heap;
    TexBlock *tex_blocks;
    GxmTexture *textures;
    GxmTexture *bound[8];
    void *defer_free[DEFER_RING][DEFER_FREE_CAP];
    unsigned defer_free_n[DEFER_RING];

    VertEntry vcache[VERT_CACHE_CAP];
    FragEntry fcache[FRAG_CACHE_CAP];
    FragEntry *recent_fragment[64][2];
    unsigned vcache_count, fcache_count;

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

    int vp_x, vp_y, vp_w, vp_h;
    int sc_on, sc_x, sc_y, sc_w, sc_h;
    int cull_mode;
    int depth_cmp, depth_func, depth_upd;
    int blend_type, blend_src, blend_dst, blend_op;
    SceGxmBlendInfo blend_info;
    uint32_t blend_key;
    uint64_t copy_ticket;
    size_t copy_sizes[8];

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

    uint64_t prof_last_us, prof_swap_us, prof_draw_us, prof_flush_us, prof_copy_us;
    unsigned prof_frames, prof_draws, prof_vcomp, prof_fcomp, prof_reads, prof_max_fverts, cur_fverts;
    unsigned prof_primitive_trimmed, prof_primitive_skipped;
    unsigned prof_static_hits, prof_dyn_hits;
    unsigned prof_stream_draws, prof_stream_vertices;
    unsigned prof_static_vertices, prof_dynamic_vertices;
    unsigned prof_static_submits, prof_dynamic_submits, prof_static_submit_vertices, prof_dynamic_submit_vertices;
} GxmState;

typedef struct {
    GpuMem prefix_color, prefix_depth, low_color, low_depth;
    SceGxmColorSurface prefix_surface, low_surface;
    SceGxmDepthStencilSurface prefix_ds, low_ds;
    SceGxmTexture prefix_tex, prefix_z, low_tex, low_z;
} BackgroundSlot;

typedef struct {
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
} BackgroundState;

typedef struct {
    int stage;
    char main[40], sub[64];
    uint64_t last_present;
} HitchScene;

enum { NATIVE_PACKET_COUNT = 1024, NATIVE_PACKET_STAGES = 3, NATIVE_FRAGMENT_WORDS = 96 };

typedef struct {
    int ord[4], cin[4], ain[4], cop[4], aop[4];
    float konst_alpha;
} NativePacketStage;

typedef struct {
    const void *shape, *vertices;
    unsigned generation;
    unsigned blend_key, render;
    int nverts, prim, depth_clamp, depth_write, blend_type, blend_src, blend_dst, blend_op;
    int mode[4], tg[4], tg2[4], acmp[4], chan[2][4], chanfn[2][4];
    float fog_type, mat_alpha, reg_alpha[4];
    unsigned stages;
    NativePacketStage stage[NATIVE_PACKET_STAGES];
    uint16_t texture_alpha[8];
    VertEntry *ve;
    FragEntry *fe;
    SceGxmFragmentProgram *fp;
    unsigned alpha_elided, alpha_strategy, blend_elided, fragment_bytes;
    float fragment[NATIVE_FRAGMENT_WORDS];
} NativeDrawPacket;

enum {
    ZGX_SLOTS = 4096u,
    ZGX_MAX_DRAWS = 4u,
    ZGX_FRAG_WORDS = 96u,
    ZGX_MODELS = 512u,
    ZGX_MODEL_POOL = 4096u
};

typedef struct {
    VertEntry *ve;
    FragEntry *fe;
    SceGxmFragmentProgram *fp;
    GxmTexture *tex[8];
    SceGxmTexture tex_desc[8];
    const void *vbo;
    unsigned nverts;
    int prim;
    int cull_gx;
    int no_cull;
    unsigned frag_bytes;
    float frag_blob[ZGX_FRAG_WORDS];
    int16_t fog_off;
    int16_t fog_col_off;
    int16_t v_mat_off;
    int16_t v_amb_off;
    int16_t v_texmtx_off[4];
    uint8_t tex_mask;
    uint8_t needs_lights;
    uint8_t texmtx_mask;
    uint8_t scroll_texmtx_mask;
    uint8_t amb_scalable;
    uint16_t specular_coords;
    float mat[4];
    float amb[4];
    float base_amb[3];
    float texmtx[4][16];
} ZeroGxDraw;

typedef struct {
    const void *shape;
    unsigned vbo_gen;
    unsigned tex_gen;
    unsigned render_policy;
    unsigned light_mask;
    int light_attn;
    unsigned avdisp_mode;
    uint32_t in_blend_key;
    int depth_cmp;
    int depth_func;
    int depth_upd;
    float ambient[3];
    float shape_base_amb[3];
    int acmp[4];
    const GxmTexture *retained_texture;
    uint8_t fog_type;
    uint8_t needs_lights;
    uint8_t amb_scalable;
    uint8_t is_deform;
    uint8_t specular;
    uint8_t ready;
    uint8_t failed;
    uint8_t draw_count;
    ZeroGxDraw draws[ZGX_MAX_DRAWS];
} ZeroGxEntry;

typedef struct {
    const void *model;
    unsigned vbo_gen;
    unsigned tex_gen;
    unsigned render_policy;
    unsigned light_mask;
    int light_attn;
    unsigned avdisp_mode;
    uint32_t in_blend_key;
    int depth_cmp;
    int depth_func;
    int depth_upd;
    float ambient[3];
    uint8_t fog_type;
    int acmp[4];
    uint8_t shape_fog_off;
    uint8_t needs_lights;
    uint8_t amb_scalable;
    uint8_t ready;
    uint8_t failed;
    uint16_t first_draw;
    uint16_t draw_count;
    uint16_t orig_draw_count;
} ZeroGxModel;

typedef struct {
    ZeroGxEntry entries[ZGX_SLOTS];
    ZeroGxModel models[ZGX_MODELS];
    ZeroGxDraw model_pool[ZGX_MODEL_POOL];
    unsigned model_pool_used;
    ZeroGxEntry *capturing;
    unsigned tex_gen;
    unsigned hits, misses, map_hits;
    unsigned model_hits, draws_merged;
} ZeroGxState;

/* Shared backend state (defined in gxm_backend.c) */
extern GxmState gxm;
extern GxmDiagnosticState diagnostic;
extern BackgroundState background;
extern HitchScene hitch_scene;
extern const unsigned scene_sizes[SCENE_TIERS][2];
extern int main_game_render;
extern int story_select_scene;
extern unsigned safe_scene_draws;
extern int native_packets_enabled;
extern int native_packet_stage;
extern unsigned native_packet_hits, native_packet_misses, native_packet_blobs;
extern unsigned particle_model_count;
extern int dev_stage_barrier;

/* Shared render-thread state (defined in gxm_thread.c) */
extern int rt_enabled;
extern SceUID rt_owner, rt_producer;
extern unsigned rt_present_drains_static;
extern unsigned rt_particle_hint, rt_actor_reference, rt_texmtx2_mask;
extern unsigned rt_specular_coords;
extern unsigned rt_shader_serial, rt_projection_serial, rt_lighting_serial, rt_fog_serial;
extern const GxTevConsts *rt_core_tev;
extern GxmTexture *const *rt_draw_textures;
extern const SceGxmTexture *rt_draw_descriptors;

static inline int rt_on_producer(void) {
    return rt_enabled && sceKernelGetThreadId() == rt_producer;
}

/* Shared uniform/batch/zero-gx state */
extern unsigned uniform_fast_uploads, uniform_api_uploads;
extern int shared_vertex_enabled, shared_fragment_enabled;
extern unsigned shared_uploads, shared_reused, shared_bytes;
extern GpuMem platform_geometry;
extern ZeroGxState zgx;

typedef struct { int x, y, w, h; } GxmMapRect;

/* Core backend internal functions (gxm_backend.c) */
int gpu_alloc(GpuMem *m, SceKernelMemBlockType type, size_t size, int kind);
void gpu_free(GpuMem *m);
void gxm_fail(const char *where, int rc);
void gxm_dump_runtime_errors(FILE *out);
uint32_t param_floats(const SceGxmProgramParameter *p, uint32_t max_n);
void apply_viewport_scissor(void);
void apply_depth_cull(void);
void ensure_scene(int force_clear);
void flush_batch(void);
void flush_vertex_batch(void);
VertEntry *get_vert_prog(const GxVertKey *key);
SceGxmFragmentProgram *get_blended_frag(FragEntry *fe, const VertEntry *ve, uint32_t bk);
unsigned gxm_draw_index_count(int prim, unsigned nverts, SceGxmPrimitiveType *type, unsigned *used);
void copy_dynamic_vertices(void *dest, const void *source, unsigned count, unsigned bytes);
void submit_draw_with_blob(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                           const GxDrawConsts *c, const GxTevConsts *t,
                           GxmTexture *const tex[8], int prim, int no_cull,
                           const void *vstream, const void *rstream, unsigned nverts,
                           UniformTags tags, const void *fragment_blob, unsigned fragment_bytes,
                           const void *vertex_blob, unsigned vertex_bytes);
StaticBounds static_bounds_make(const void *vertices, const float *source, unsigned count);
void static_bounds_store(const StaticBounds *new_bounds);
int static_geometry_visible(const void *vertices, unsigned count,
                            const float mv[16], const float proj[16], int *tested);
int whale_probe_active(void);
void whale_probe_draw(const VertEntry *ve, const FragEntry *fe, const GxDrawConsts *c,
                      const GxTevConsts *t, GxmTexture *const tex[8], const void *vstream, unsigned nverts);
SceGxmTextureAddrMode gxm_wrap(int mode);
unsigned gxm_filter_state(const GxmTexture *t, int mip, int min, int mag);

bool gxm_init(int width, int height, bool vsync, int msaa);
void gxm_shutdown(void);
void gxm_begin_frame(void);
void gxm_present(void);
void gxm_resize(int w, int h);
void gxm_vsync(int on);
void gxm_clear(const int *rect, uint32_t rgba, float z, int force);
void gxm_viewport(int x, int y, int w, int h);
void gxm_scissor(int x, int y, int w, int h);
void gxm_blend(int type, int src, int dst, int op);
void gxm_depth(int compare, int func, int update);
void gxm_cull(int mode);
void gxm_bind_tex(int stage, void *handle);
void *gxm_tex_create(const uint32_t *rgba, int w, int h, int ws, int wt, int mipmap);
void *gxm_tex_create_prepared(const SmbitaPreparedTexture *p, const void *pixels, int ws, int wt);
void gxm_tex_destroy(void *handle);
void gxm_tex_image(void **handle, const uint32_t *rgba, int w, int h);
void gxm_tex_wrap(void *handle, int ws, int wt);
void gxm_tex_lod(void *handle, int mip, int min, int mag, float lo, float hi, float bias, int aniso);
void gxm_draw(const GxDrawCall *d);
uint64_t gxm_copy_tex(void **handle, int x, int y, int w, int h, int dw, int dh, int cf);
int gxm_copy_tex_result(uint64_t ticket, void *raw, void *conv, int wait);
int gxm_read_pixels(int x, int y, int w, int h, int z, void *out);
int gxm_read_pixels_box(int x, int y, int w, int h, int dw, int dh, void *out);
int gxm_read_frame(unsigned char **rgb, int *w, int *h);
int gxm_capture(void);
void gxm_restore(float b);

/* Raw (owner-thread) backend hooks wrapped by gxm_thread.c */
int rt_raw_set_native_packets(int stage_id);
void rt_raw_particle_register(const void *model);
int rt_raw_particle_registered(const void *model);
void rt_raw_diagnostic_menu_pass(unsigned pass);
void rt_raw_diagnostic_dim_quad(int active);
void rt_raw_workload_probe_update(int stage_id, int theme, const char *main_mode, const char *sub_mode);
void *rt_raw_alloc_static_vbo(size_t bytes);
unsigned rt_raw_static_vbo_generation(void);
void rt_raw_static_bounds(const void *vertices, const float *source, unsigned count);
int rt_raw_early_visible(const void *vertices, unsigned count, const float mv[16], const float proj[16]);
void rt_raw_prof_snapshot(SmbitaRegionSnapshot *out);
void *rt_raw_prepared_texture(const void *raw, unsigned w, unsigned h, unsigned fmt, int ws, int wt, int mipmap);
void rt_raw_draw_minimap_terrain(const GxDrawCall *draw);
void *rt_raw_stage_atlas_create(const void *pixels, unsigned width, unsigned height, unsigned levels);
void rt_raw_stage_atlas_destroy(void *texture);
int rt_raw_draw_material_batch(GxDrawCall *draw, void *const *handles, unsigned count, int cull);
int rt_raw_draw_stage_atlas(GxDrawCall *draw, GxDrawConsts *constants, void *texture, int cull, int atlas_addressing);
int rt_raw_dev_stage_barrier(void);

/* Uniform plan & shared UBO helpers (gxm_uniforms.c) */
void vertex_uniform_plan(VertEntry *entry);
void fragment_uniform_plan(FragEntry *entry);
void uniform_plan_upload(const UniformPlan *plan, void *buffer, const GxDrawConsts *draw,
                         const GxTevConsts *tev, GxmTexture *const textures[8]);
int shared_plan(SceGxmProgram *program, SharedUniforms *out, int fragment);
int shared_init(FILE *log);
void shared_dump_layout(const SceGxmProgram *program);

/* Background resolution & minimap cache passes (gxm_passes.c) */
int background_init_without_showing_test(FILE *log);
void background_select_resolution(unsigned tier);
int background_begin_scene(void);
int background_compatible(void);
void background_finish(int with_background);
void background_shutdown(void);
void rt_raw_background_begin(void);
void rt_raw_background_end(void);
int rt_raw_background_enabled(void);
void rt_raw_world_end(void);
int minimap_cache_init(void);
void minimap_cache_free(void);
int minimap_cache_viewport(void);
int minimap_cache_active(void);
unsigned minimap_cache_target_size(void);
void minimap_cache_begin(const GxmMapRect *rect);
void minimap_cache_end(void);
void minimap_cache_blit(void);

/* Moving-platform batching & native draw packets (gxm_batch.c) */
int platform_record(VertEntry *vertex, FragEntry *fragment, SceGxmFragmentProgram *program,
                    const GxDrawConsts *draw, const GxTevConsts *tev, GxmTexture *const tex[8],
                    int primitive, int no_cull, const void *stream, unsigned n);
void platform_flush(void);
void platform_report(void);
NativeDrawPacket *native_packet_slot(const GxDrawCall *d, unsigned render);
int native_packet_match(const NativeDrawPacket *p, const GxDrawCall *d, unsigned render);
void native_packet_fragment_update(NativeDrawPacket *p, const GxDrawConsts *c, const GxTevConsts *t, int capture);
void native_packet_save(NativeDrawPacket *p, const GxDrawCall *d, unsigned render,
                        VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                        unsigned alpha_elided, unsigned alpha_strategy, unsigned blend_elided,
                        int retain_fragment_blob);

/* Zero-GX retained shape/model cache (gxm_zero_gx.c) */
void zgx_init_minimap_shader(void);
void zgx_shape_base_ambient(const void *shape, float out[3]);
unsigned zgx_current_render_policy(void);
int zgx_draws_mergeable(const ZeroGxDraw *a, const ZeroGxDraw *b);
void zgx_record_draw(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                     const GxDrawCall *d, const GxDrawConsts *c, const GxTevConsts *t);
int zgx_submit_draws(const ZeroGxDraw *draws, unsigned count,
                     const GxDrawConsts *dc, const GxTevConsts *tc,
                     const float ambient[3], int amb_changed,
                     const float *custom_tex_mtx, int threaded, const float *specular);
void rt_raw_zgx_invalidate(void);
int rt_raw_retained_shape(const void *shape, const void *object, const float ambient[3],
                          unsigned light_mask, int light_attn, unsigned avdisp_mode, int fog_off);
void retained_report(void);

/* Shared upstream gx_core hooks & serials */
extern int g_smbita_prof_sample;
extern int g_smbita_actor_reference __attribute__((weak));
extern unsigned g_smbita_particle_hint __attribute__((weak));
extern unsigned g_smbita_shader_structure_serial __attribute__((weak));
extern const GxTevConsts *const g_smbita_core_tev_constants __attribute__((weak));
extern const GxDrawConsts *const g_smbita_core_draw_constants __attribute__((weak));
extern unsigned g_smbita_projection_serial __attribute__((weak));
extern unsigned g_smbita_lighting_serial __attribute__((weak));
extern unsigned g_smbita_fog_serial __attribute__((weak));
extern int smbita_gx_sync_live_state(const GxDrawConsts **out_dc, const GxTevConsts **out_tc,
                                     int need_lights, int shape_fog_off, uint8_t *out_fog_type) __attribute__((weak));
extern unsigned smbita_gx_zgx_texmtx2_mask(void) __attribute__((weak));
extern unsigned smbita_gx_zgx_specular_coords(void);
extern void smbita_gx_zgx_specular_matrices(float matrices[4][16]);

/* Render thread telemetry & capture hooks (gxm_thread.c) */
void rt_before_present_log(uint64_t now, uint64_t swap);
void rt_zgx_finish_capture(void);
size_t rt_format_metrics(char *line, size_t capacity);

#endif
