#include "gxm_internal.h"

int rt_enabled;
SceUID rt_owner = -1, rt_producer = -1;
unsigned rt_present_drains_static;
unsigned rt_particle_hint, rt_actor_reference, rt_texmtx2_mask;
unsigned rt_specular_coords;
unsigned rt_shader_serial, rt_projection_serial, rt_lighting_serial, rt_fog_serial;
const GxTevConsts *rt_core_tev;
GxmTexture *const *rt_draw_textures;
const SceGxmTexture *rt_draw_descriptors;

/* The game records immutable GX output. The render thread is the sole GXM
 * context owner. Commands in a slot run in order, including partial slots
 * published at resource and stage barriers. */
enum { RT_ARENA_BYTES = 3 * 1024 * 1024, RT_SLOT_COUNT = 2 };
#include "vita_render_jobs.h"
#include "gx_ui_quad.h"
static unsigned core0_features;
unsigned smbita_core0_features(void) { return core0_features; }
enum RtOp {
    RT_CALL, RT_BEGIN, RT_PRESENT, RT_CLEAR, RT_VIEWPORT, RT_SCISSOR,
    RT_BLEND, RT_DEPTH, RT_CULL, RT_BIND, RT_DRAW, RT_WORLD_END,
    RT_BACKGROUND_BEGIN, RT_BACKGROUND_END, RT_SCENE, RT_LOG, RT_CONSTANTS,
    RT_ZGX_BEGIN, RT_ZGX_END, RT_ZGX_REPLAY, RT_ZGX_MODEL_REPLAY, RT_ZGX_DEFORM_DRAW, RT_SAMPLER, RT_MAP_BEGIN, RT_MAP_END, RT_MAP_BLIT,
    RT_UI_QUAD, RT_STATIC_BOUNDS, RT_TEX_CREATE, RT_TEX_DESTROY
};

typedef struct { unsigned op, bytes; } RtHeader;
typedef struct { unsigned char *data; size_t used; SceUID free; atomic_bool published; } RtSlot;
typedef struct { void (*function)(void *); void *argument; } RtCall;
typedef struct { int a, b, c, d; } RtInts;
typedef struct { RtInts box; uint32_t rgba; float z; int force, has_rect; } RtClear;
typedef struct { int stage, snapshot; GxmTexture *texture; SceGxmTexture descriptor; } RtBind;
typedef struct {
    GxmTexture *texture;
    int wrap, u, v, mip, min, mag, aniso;
    float lo, hi, bias;
} RtSampler;
typedef struct {
    GxmTexture *texture;
    SmbitaPreparedTexture prepared;
    int w, h, u, v, mip;
    unsigned host_prepared;
    _Alignas(4) unsigned char pixels[];
} RtTextureUpload;
typedef struct { int stage, theme; char main[40], sub[64]; } RtScene;
typedef struct {
    RtInts viewport, scissor, blend, depth;
    unsigned valid;
    int cull;
} RtRaster;
enum { RT_VP = 1, RT_SC = 2, RT_BL = 4, RT_DP = 8, RT_CU = 16 };

typedef struct {
    const float *resident;
    uint8_t arena_vertices;
    unsigned vertices, has_rects, generation, serial, shader_serial;
    unsigned projection, lighting, fog;
    uint8_t core_tev, actor, particle, primitive, no_cull, clamp, texmtx2;
    uint16_t specular_coords;
    _Alignas(16) unsigned char data[];
} RtDraw;

typedef struct {
    SmbitaLoadProfFrame profile;
    uint64_t active, wait, producer_gap, iso;
    unsigned barriers, bytes, vertex_bytes, overflow, static_full, captures;
    unsigned vertex_slab, frame_number;
} RtPresent;
static const RtPresent *rt_submitted_frame;

_Static_assert(sizeof(SceGxmTexture) == 16, "GXM texture descriptor ABI");

/* Each end owns its copy. Only changed, shader-visible ranges cross the
 * queue; an inactive range is refreshed before its next use. */
typedef struct { GxDrawConsts draw; GxTevConsts tev; } RtConstants;
typedef struct { uint64_t mask; uint8_t stages, ind_stages; unsigned char data[]; } RtDelta;

enum RtRange { RT_FIXED, RT_STAGE, RT_INDIRECT, RT_TEXMTX, RT_POSTMTX, RT_FRAME_DRAW, RT_FRAME_LIGHTS };
typedef struct { uint16_t offset, bytes; uint8_t kind, coord; } RtField;
enum {
    RT_DRAW_PROJ, RT_DRAW_MV, RT_DRAW_NRM, RT_DRAW_MODE, RT_DRAW_TG, RT_DRAW_TG2,
    RT_DRAW_ACMP, RT_DRAW_TEV_C0, RT_DRAW_TEV_C1, RT_DRAW_FOG, RT_DRAW_FOG_COLOR,
    RT_DRAW_EFB_SCALE, RT_DRAW_TEXMTX0,
    RT_TEV_LPOS = RT_DRAW_TEXMTX0 + 20
};
#define RT_FIELD(member, kind) {offsetof(RtConstants, member), sizeof(((RtConstants *)0)->member), kind, 0}
#define RT_FIXED_FIELD(member) RT_FIELD(member, RT_FIXED)
#define RT_ARRAY_FIELD(member, kind, coord) {offsetof(RtConstants, member[coord]), sizeof(((RtConstants *)0)->member[0]), kind, coord}
#define RT_MATRIX_FIELDS(member, kind) \
    RT_ARRAY_FIELD(member, kind, 0), RT_ARRAY_FIELD(member, kind, 1), \
    RT_ARRAY_FIELD(member, kind, 2), RT_ARRAY_FIELD(member, kind, 3), \
    RT_ARRAY_FIELD(member, kind, 4), RT_ARRAY_FIELD(member, kind, 5), \
    RT_ARRAY_FIELD(member, kind, 6), RT_ARRAY_FIELD(member, kind, 7)
static const RtField rt_fields[] = {
    [RT_DRAW_PROJ] = RT_FIELD(draw.proj, RT_FRAME_DRAW),
    [RT_DRAW_MV] = RT_FIXED_FIELD(draw.mv),
    [RT_DRAW_NRM] = RT_FIXED_FIELD(draw.nrm),
    [RT_DRAW_MODE] = RT_FIXED_FIELD(draw.mode),
    [RT_DRAW_TG] = RT_FIXED_FIELD(draw.tg),
    [RT_DRAW_TG2] = RT_FIXED_FIELD(draw.tg2),
    [RT_DRAW_ACMP] = RT_FIXED_FIELD(draw.acmp),
    [RT_DRAW_TEV_C0] = RT_FIXED_FIELD(draw.tev_c0),
    [RT_DRAW_TEV_C1] = RT_FIXED_FIELD(draw.tev_c1),
    [RT_DRAW_FOG] = RT_FIELD(draw.fog, RT_FRAME_DRAW),
    [RT_DRAW_FOG_COLOR] = RT_FIELD(draw.fog_color, RT_FRAME_DRAW),
    [RT_DRAW_EFB_SCALE] = RT_FIELD(draw.efb_scale, RT_FRAME_DRAW),
    [RT_DRAW_TEXMTX0] = RT_MATRIX_FIELDS(draw.texmtx, RT_TEXMTX),
    RT_MATRIX_FIELDS(tev.tg_post, RT_POSTMTX),
    RT_FIXED_FIELD(tev.chan), RT_FIXED_FIELD(tev.chanfn), RT_FIXED_FIELD(tev.mat), RT_FIXED_FIELD(tev.amb),
    [RT_TEV_LPOS] = RT_FIELD(tev.lpos, RT_FRAME_LIGHTS), RT_FIELD(tev.ldir, RT_FRAME_LIGHTS), RT_FIELD(tev.lcos, RT_FRAME_LIGHTS),
    RT_FIELD(tev.ldist, RT_FRAME_LIGHTS), RT_FIELD(tev.lcol, RT_FRAME_LIGHTS),
    RT_ARRAY_FIELD(tev.cin, RT_STAGE, 0), RT_ARRAY_FIELD(tev.ain, RT_STAGE, 0),
    RT_ARRAY_FIELD(tev.cop, RT_STAGE, 0), RT_ARRAY_FIELD(tev.aop, RT_STAGE, 0),
    RT_ARRAY_FIELD(tev.ord, RT_STAGE, 0), RT_FIXED_FIELD(tev.konst), RT_FIXED_FIELD(tev.reg),
    RT_FIXED_FIELD(tev.misc), RT_ARRAY_FIELD(tev.iord, RT_INDIRECT, 0),
    RT_FIXED_FIELD(tev.imtx), RT_ARRAY_FIELD(tev.tind, RT_STAGE, 0)
};
#undef RT_MATRIX_FIELDS
#undef RT_ARRAY_FIELD
#undef RT_FIXED_FIELD
#undef RT_FIELD
enum { RT_FIELDS = sizeof(rt_fields) / sizeof(rt_fields[0]) };
_Static_assert(RT_FIELDS <= 64, "render constant delta mask");


static unsigned rt_field_size(const RtField *field, unsigned stages, unsigned ind_stages) {
    if (field->kind == RT_STAGE) return field->bytes * stages;
    if (field->kind == RT_INDIRECT) return field->bytes * ind_stages;
    return field->bytes;
}

static const unsigned char *rt_field_source(const GxDrawConsts *draw, const GxTevConsts *tev, const RtField *field) {
    if (field->offset < offsetof(RtConstants, tev)) return (const unsigned char *)draw + field->offset;
    return (const unsigned char *)tev + (field->offset - offsetof(RtConstants, tev));
}

static void rt_delta_apply(RtConstants *state, const RtDelta *command) {
    const unsigned char *data = command->data;
    for (uint64_t mask = command->mask; mask; mask &= mask - 1u) {
        const RtField *field = rt_fields + __builtin_ctzll(mask);
        const unsigned bytes = rt_field_size(field, command->stages, command->ind_stages);
        memcpy((unsigned char *)state + field->offset, data, bytes);
        data += bytes;
    }
}


static struct {
    RtSlot slots[RT_SLOT_COUNT];
    struct { float *data; atomic_bool busy; } vertex_slabs[RT_SLOT_COUNT];
    unsigned vertex_index, vertex_used;
    unsigned copy_frames, direct_bytes, copied_bytes;
    unsigned ui_quads, water_cached_bytes;
    unsigned next_frames, frame_number, replay_reject[9], replay_full, replay_pending, replay_ambient, replay_custom, specular_hits;
    SceUID pending;
    unsigned write, read;
    int leased, static_full, stage_barrier, producer_affinity;
    atomic_bool quit;
    atomic_uint generation, tex_generation;
    atomic_uint completed_frames;
    GxmTexture *bound[8];
    RtRaster raster;
    RtConstants constants;
    unsigned live_proj_serial, live_fog_serial, live_light_serial;
    uintptr_t static_base;
    uint64_t began, wait;
    unsigned barriers, bytes, vertex_bytes, overflow;
    unsigned background_prefix, whole_scene, menu_dim, replay_enabled, game_play, game_ready, author_play, producer_fast;
    unsigned map_period, map_age, map_valid, map_pending, map_deferred, world_ended;
    unsigned captures_this_frame;
    unsigned texture_batch, texture_upload_bytes, texture_batch_ops, texture_batch_zgx_invalidate;
    unsigned map_frames, map_refreshes, map_reuses, map_defers, map_overlaps;
    int stage, map_stage, map_zoom;
    GxmMapRect map_rect;
} rt;

/* Packed Water vertices are read by the CPU render worker, which uploads
 * them to its own fenced GXM ring. The producer never overwrites a bank
 * before both frames that can borrow it have been consumed. */
enum { RT_WATER_BANKS = 3, RT_WATER_VERTICES = 4608 };
static struct {
    _Alignas(16) float data[RT_WATER_VERTICES * 16];
    unsigned epoch, used;
    int valid;
} rt_water[RT_WATER_BANKS];

static unsigned rt_water_bank(void) {
    return (rt.frame_number / 2u) % RT_WATER_BANKS;
}

float *smbita_rt_water_reserve(unsigned vertices) {
    if (!rt_on_producer() || !rt.producer_fast || !(core0_features & 2048u) ||
        !vertices || vertices > RT_WATER_VERTICES || (rt.frame_number & 1u)) return NULL;
    const unsigned index = rt_water_bank();
    if (!rt_water[index].valid || rt_water[index].epoch != rt.frame_number) {
        if (rt_water[index].valid) {
            const unsigned completed = atomic_load_explicit(&rt.completed_frames, memory_order_acquire);
            if ((int32_t)(completed - (rt_water[index].epoch + 2u)) < 0) return NULL;
        }
        rt_water[index].epoch = rt.frame_number;
        rt_water[index].used = 0;
        rt_water[index].valid = 1;
    }
    if (vertices > RT_WATER_VERTICES - rt_water[index].used) return NULL;
    float *buffer = rt_water[index].data + rt_water[index].used * 16u;
    rt_water[index].used += vertices;
    return buffer;
}

static int rt_has_water_verts(const float *vertices, size_t bytes) {
    const unsigned index = rt_water_bank();
    if (!rt_water[index].valid || rt_water[index].epoch != (rt.frame_number & ~1u)) return 0;
    const size_t offset = (uintptr_t)vertices - (uintptr_t)rt_water[index].data;
    const size_t used = (size_t)rt_water[index].used * 64u;
    return offset < used && bytes <= used - offset;
}

unsigned smbita_render_frame_serial(void) { return rt_enabled ? rt.frame_number : gxm.prof_frames; }

static struct {
    RtConstants constants;
    GxmTexture *textures[8];
    SceGxmTexture descriptors[8];
} rt_render;

/* The producer owns each ticket's key. The renderer owns its native draws and
 * publishes the outcome once. Cache generations change only at a drained
 * resource or static-arena boundary. */
enum { RT_ZGX_PENDING=1, RT_ZGX_REJECTED=2, RT_ZGX_READY=4, RT_ZGX_LIGHTS=8, RT_ZGX_AMBIENT=16 };
typedef struct {
    const void *shape;
    unsigned vbo_gen, tex_gen, light_mask, mode, policy;
    int light_attn;
    RtInts blend, depth;
    int acmp[4];
    unsigned fog, deform_draws, specular, live_matrix;
    float specular_light[3];
    float material[9];
} RtZgxKey;
typedef struct {
    RtZgxKey key;
    float ambient[3];
    unsigned vertices[ZGX_MAX_DRAWS];
    unsigned capture_frame, attempts, draw_count;
    atomic_uint result;
} RtZgxTicket;
typedef struct { RtZgxKey key; float ambient[3], base_amb[3]; unsigned index; } RtZgxBegin;
typedef struct { unsigned index, draws; } RtZgxEnd;
typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned index, custom, specular;
    float texmtx[];
} RtZgxReplay;

static RtZgxTicket rt_tickets[ZGX_SLOTS];
static unsigned rt_zgx_expected, rt_deform_replays, rt_deform_captures;
static int rt_zgx_recording = -1;

static void rt_zgx_start_worker(const RtZgxBegin *command) {
    const RtZgxKey *key = &command->key;
    ZeroGxEntry *entry = &zgx.entries[command->index];
    memset(entry, 0, sizeof *entry);
    zgx.capturing = NULL;
    if (!gxm.ready || key->tex_gen != zgx.tex_gen || key->vbo_gen != gxm.static_vbo_generation ||
        diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (!key->deform_draws && key->policy != zgx_current_render_policy())) return;
    entry->shape = key->shape;
    entry->vbo_gen = key->vbo_gen;
    entry->tex_gen = key->tex_gen;
    entry->render_policy = key->policy;
    entry->light_mask = key->light_mask;
    entry->light_attn = key->light_attn;
    entry->avdisp_mode = key->mode;
    entry->in_blend_key = gxm.blend_key;
    entry->depth_cmp = key->depth.a;
    entry->depth_func = key->depth.b;
    entry->depth_upd = key->depth.c;
    entry->amb_scalable = 1;
    entry->is_deform = key->deform_draws != 0;
    entry->specular = key->specular;
    entry->fog_type = key->fog;
    memcpy(entry->acmp, key->acmp, sizeof entry->acmp);
    memcpy(entry->ambient, command->ambient, sizeof entry->ambient);
    memcpy(entry->shape_base_amb, command->base_amb, sizeof entry->shape_base_amb);
    zgx.capturing = entry;
}
static void rt_zgx_finish_worker(const RtZgxEnd *command) {
    ZeroGxEntry *entry = &zgx.entries[command->index];
    unsigned result = RT_ZGX_REJECTED | (unsigned)(entry->failed ? entry->failed : 7) << 8;
    if (zgx.capturing == entry && !entry->failed && command->draws &&
        entry->draw_count == command->draws &&
        (!entry->is_deform || rt_tickets[command->index].key.deform_draws == command->draws)) {
        entry->ready = 1;
        rt_tickets[command->index].draw_count = entry->draw_count;
        if (entry->is_deform) ++rt_deform_captures;
        for (unsigned i = 0; i < entry->draw_count; ++i)
            rt_tickets[command->index].vertices[i] = entry->draws[i].nverts;
        result = RT_ZGX_READY | (entry->needs_lights ? RT_ZGX_LIGHTS : 0) |
            (entry->amb_scalable ? RT_ZGX_AMBIENT : 0);
    }
    zgx.capturing = NULL;
    atomic_store_explicit(&rt_tickets[command->index].result, result, memory_order_release);
}
static void rt_zgx_replay_worker(const RtZgxReplay *command) {
    const ZeroGxEntry *entry = &zgx.entries[command->index];
    if (!entry->ready || gxm.static_vbo_generation != entry->vbo_gen || zgx.tex_gen != entry->tex_gen ||
        gxm.blend_key != entry->in_blend_key || gxm.depth_cmp != entry->depth_cmp ||
        gxm.depth_func != entry->depth_func || gxm.depth_upd != entry->depth_upd ||
        entry->render_policy != zgx_current_render_policy()) {
        gxm_fail("threaded native packet generation or raster state", -1);
        return;
    }
    GxDrawConsts *dc = &rt_render.constants.draw;
    float saved_mv[16], saved_nrm[16];
    memcpy(saved_mv, dc->mv, sizeof saved_mv);
    memcpy(saved_nrm, dc->nrm, sizeof saved_nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);
    const int ambient_changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
    const float *specular = command->specular ? command->texmtx + (command->custom ? 12 : 0) : NULL;
    zgx_submit_draws(entry->draws, entry->draw_count, dc, &rt_render.constants.tev, command->ambient,
                     ambient_changed, command->custom ? command->texmtx : NULL, 1, specular);
    memcpy(dc->mv, saved_mv, sizeof dc->mv);
    memcpy(dc->nrm, saved_nrm, sizeof dc->nrm);
}

enum { RT_MODEL_SHAPES = 128 };
typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned count, ordered, live_matrix, specular;
    uint16_t indices[];
} RtZgxModel;

static int rt_zgx_entry_live(const ZeroGxEntry *entry) {
    return entry->ready && gxm.static_vbo_generation == entry->vbo_gen &&
        zgx.tex_gen == entry->tex_gen && gxm.blend_key == entry->in_blend_key &&
        gxm.depth_cmp == entry->depth_cmp && gxm.depth_func == entry->depth_func &&
        gxm.depth_upd == entry->depth_upd &&
        (entry->is_deform || entry->render_policy == zgx_current_render_policy());
}

static void rt_zgx_model_worker(const RtZgxModel *command) {
    const float *tail = (const float *)(command->indices + ((command->count + 1u) & ~1u));
    const float *custom = command->live_matrix ? tail : NULL;
    const float *specular = command->specular ? tail + (command->live_matrix ? 12u : 0u) : NULL;
    const ZeroGxDraw *draws[RT_MODEL_SHAPES * ZGX_MAX_DRAWS];
    uint8_t draw_amb_changed[RT_MODEL_SHAPES * ZGX_MAX_DRAWS];
    unsigned count = 0;
    for (unsigned i = 0; i < command->count; ++i) {
        const ZeroGxEntry *entry = &zgx.entries[command->indices[i]];
        const int changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
        if (!rt_zgx_entry_live(entry) || (changed && !entry->amb_scalable)) {
            gxm_fail("threaded native model state", -1);
            return;
        }
        for (unsigned j = 0; j < entry->draw_count; ++j) {
            draw_amb_changed[count] = (uint8_t)changed;
            draws[count++] = &entry->draws[j];
        }
    }
    GxDrawConsts *dc = &rt_render.constants.draw;
    float mv[16], nrm[16];
    memcpy(mv, dc->mv, sizeof mv);
    memcpy(nrm, dc->nrm, sizeof nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);

    /* Merge only adjacent complete lists with identical native packets and
     * adjacent vertex ranges. Strips keep their original restart boundaries. */
    for (unsigned i = 0; i < count;) {
        const ZeroGxDraw *first = draws[i];
        unsigned end = i + 1;
        unsigned vertices = first->nverts;
        const unsigned width = first->prim == GXD_TRIANGLES ? 3u : first->prim == GXD_QUADS ? 4u : 0;
        if (!command->ordered && width && vertices >= width && vertices % width == 0) {
            for (; end < count; ++end) {
                const ZeroGxDraw *next = draws[end];
                if (draw_amb_changed[end] != draw_amb_changed[i] ||
                    next->nverts < width || next->nverts % width ||
                    next->nverts > GXM_INDEX_VERTICES - vertices ||
                    (const uint8_t *)first->vbo + (size_t)vertices * 64u != next->vbo ||
                    !zgx_draws_mergeable(first, next)) break;
                vertices += next->nverts;
            }
        }
        ZeroGxDraw merged;
        if (end > i + 1) {
            merged = *first;
            merged.nverts = vertices;
            first = &merged;
            zgx.draws_merged += end - i - 1u;
        }
        zgx_submit_draws(first, 1, dc, &rt_render.constants.tev, command->ambient,
                         draw_amb_changed[i], custom, command->ordered, specular);
        i = end;
    }
    ++zgx.model_hits;
    memcpy(dc->mv, mv, sizeof dc->mv);
    memcpy(dc->nrm, nrm, sizeof dc->nrm);
}


typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned index, draw, vertices;
    _Alignas(16) float data[];
} RtZgxDeform;

static void rt_zgx_deform_worker(const RtZgxDeform *command) {
    const ZeroGxEntry *entry = &zgx.entries[command->index];
    if (!rt_zgx_entry_live(entry) || !entry->is_deform || command->draw >= entry->draw_count ||
        command->vertices != entry->draws[command->draw].nverts) {
        gxm_fail("threaded deformable draw state", -1);
        return;
    }
    ZeroGxDraw draw = entry->draws[command->draw];
    flush_batch();
    void *dest;
    const unsigned count = command->vertices;
    if (count > DYN_VERTS_PER_SLOT - gxm.dyn_vert_pos) {
        OverflowVertices *extra = calloc(1, sizeof *extra);
        if (!extra || !gpu_alloc(&extra->memory, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                (size_t)count * 64u, 0)) {
            free(extra);
            gxm_fail("deformable vertex overflow allocation", -1);
            return;
        }
        extra->next = gxm.overflow[gxm.ring_slot];
        gxm.overflow[gxm.ring_slot] = extra;
        dest = extra->memory.ptr;
    } else {
        const size_t vertex = (size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.dyn_vert_pos;
        dest = (uint8_t *)gxm.dyn_vbo.ptr + vertex * 64u;
        gxm.dyn_vert_pos += count;
    }
    copy_dynamic_vertices(dest, command->data, count, draw.ve->vertex_copy_bytes);
    draw.vbo = dest;

    GxDrawConsts *dc = &rt_render.constants.draw;
    float mv[16], nrm[16];
    memcpy(mv, dc->mv, sizeof mv);
    memcpy(nrm, dc->nrm, sizeof nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);
    const int changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
    if (zgx_submit_draws(&draw, 1, dc, &rt_render.constants.tev, command->ambient, changed, NULL, 2, NULL))
        ++rt_deform_replays;
    memcpy(dc->mv, mv, sizeof dc->mv);
    memcpy(dc->nrm, nrm, sizeof dc->nrm);
}



static struct {
    uint64_t segment, active, total_core0, total_core1, total_wait;
    unsigned frames, barriers, peak_bytes, peak_vertex_bytes, overflow, peak_captures;
} rt_stats;

static size_t rt_align(size_t size) { return (size + 15u) & ~(size_t)15u; }

enum { RT_VERTEX_BYTES = 1024 * 1024 };

float *smbita_rt_reserve_verts(unsigned vertices) {
    if (!rt_enabled || !rt.producer_fast || !vertices || vertices > RT_VERTEX_BYTES / 64u)
        return NULL;
    const unsigned bytes = vertices * 64u;
    const unsigned index = rt.vertex_index;
    if (!rt.vertex_slabs[index].data || atomic_load_explicit(&rt.vertex_slabs[index].busy, memory_order_acquire) ||
        bytes > RT_VERTEX_BYTES - rt.vertex_used)
        return NULL;
    float *data = rt.vertex_slabs[index].data + rt.vertex_used / sizeof(float);
    rt.vertex_used += bytes;
    return data;
}

int smbita_rt_extend_verts(const float *vertices, unsigned capacity, unsigned needed) {
    if (needed <= capacity || needed > RT_VERTEX_BYTES / 64u) return 0;
    const uintptr_t base = (uintptr_t)rt.vertex_slabs[rt.vertex_index].data;
    const uintptr_t offset = (uintptr_t)vertices - base;
    if (!base || offset > rt.vertex_used || capacity * 64u != rt.vertex_used - offset ||
        needed * 64u > RT_VERTEX_BYTES - offset)
        return 0;
    /* Only the last reservation can grow. Older submitted slices keep their
     * addresses and remain valid until this logical frame is consumed. */
    rt.vertex_used = (unsigned)offset + needed * 64u;
    return 1;
}

static int rt_has_verts(const float *vertices, size_t bytes) {
    const uintptr_t base = (uintptr_t)rt.vertex_slabs[rt.vertex_index].data;
    const uintptr_t offset = (uintptr_t)vertices - base;
    return base && offset < rt.vertex_used && bytes <= rt.vertex_used - offset;
}

static void rt_wait_slot(unsigned index) {
    const uint64_t started = sceKernelGetSystemTimeWide();
    if (sceKernelWaitSema(rt.slots[index].free, 1, NULL) < 0) abort();
    if (atomic_load_explicit(&rt.slots[index].published, memory_order_acquire)) abort();
    rt.wait += sceKernelGetSystemTimeWide() - started;
}

static void rt_publish(void) {
    if (!rt.leased) return;
    rt.leased = 0;
    atomic_store_explicit(&rt.slots[rt.write].published, 1, memory_order_release);
    rt.write ^= 1u;
    if (sceKernelSignalSema(rt.pending, 1) < 0) abort();
}

void gxm_render_thread_drain(void) {
    if (!rt_on_producer()) return;
    rt_publish();
    for (unsigned i = 0; i < RT_SLOT_COUNT; ++i) {
        rt_wait_slot(i);
        sceKernelSignalSema(rt.slots[i].free, 1);
    }
}

static void *rt_append(enum RtOp op, size_t bytes) {
    const size_t header = rt_align(sizeof(RtHeader));
    const size_t space = header + rt_align(bytes);
    if (space > RT_ARENA_BYTES) abort();
    if (rt.leased && space > RT_ARENA_BYTES - rt.slots[rt.write].used) {
        ++rt.overflow;
        rt_publish();
    }
    RtSlot *slot = &rt.slots[rt.write];
    if (!rt.leased) {
        rt_wait_slot(rt.write);
        rt.leased = 1;
        slot->used = 0;
    }
    RtHeader *command = (void *)(slot->data + slot->used);
    *command = (RtHeader){op, (unsigned)space};
    slot->used += space;
    rt.bytes += (unsigned)space;
    return (unsigned char *)command + header;
}

int smbita_rt_ui_quad(const SmbitaUiQuad *quad) {
    if (!rt_on_producer() || !(core0_features & 1024u) || !rt.world_ended ||
        rt_zgx_recording >= 0 || !rt.bound[0]) return 0;
    *(SmbitaUiQuad *)rt_append(RT_UI_QUAD, sizeof *quad) = *quad;
    ++rt.ui_quads;
    return 1;
}

enum { RT_UI_BATCH_QUADS = 32 };
static struct {
    SmbitaUiQuadState state;
    float vertices[RT_UI_BATCH_QUADS * 4][16], rects[RT_UI_BATCH_QUADS * 4][4];
    unsigned quads;
} rt_ui;

static void rt_ui_flush(void) {
    if (!rt_ui.quads) return;
    static const GxTevConsts tev;
    static const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    GxDrawConsts constants = {.mode = {0,1,1,1}};
    const SmbitaUiQuadState *state = &rt_ui.state;
    memcpy(constants.proj, state->proj, sizeof state->proj);
    memcpy(constants.mv, state->mv, sizeof state->mv);
    memcpy(constants.texmtx[0], identity, sizeof identity);
    memcpy(constants.tev_c0, state->tev_c0, sizeof state->tev_c0);
    memcpy(constants.tev_c1, state->tev_c1, sizeof state->tev_c1);
    memcpy(constants.efb_scale, state->efb_scale, sizeof state->efb_scale);
    memcpy(constants.acmp, state->acmp, sizeof state->acmp);
    constants.tg2[1] = 1;
    const GxDrawCall draw = {.prim = GXD_QUADS, .verts = rt_ui.vertices[0],
        .nverts = (int)(4u * rt_ui.quads), .rects = rt_ui.rects[0], .dc = &constants, .tc = &tev,
        .no_cull = 1, .depth_clamp = 1};
    rt_draw_textures = rt_render.textures;
    rt_draw_descriptors = rt_render.descriptors;
    rt_core_tev = NULL;
    rt_actor_reference = rt_particle_hint = rt_shader_serial = 0;
    gxm_draw(&draw);
    rt_draw_textures = NULL;
    rt_draw_descriptors = NULL;
    rt_ui.quads = 0;
}

static void rt_ui_consume(const SmbitaUiQuad *quad) {
    if (rt_ui.quads && (rt_ui.quads == RT_UI_BATCH_QUADS ||
        memcmp(&rt_ui.state, &quad->state, sizeof quad->state))) rt_ui_flush();
    if (!rt_ui.quads) rt_ui.state = quad->state;
    const unsigned first = rt_ui.quads++ * 4u;
    float rect[4] = {quad->uv[0][0], quad->uv[0][1], quad->uv[0][0], quad->uv[0][1]};
    for (unsigned i = 0; i < 4; ++i) {
        const float u = quad->uv[i][0], v = quad->uv[i][1];
        if (u < rect[0]) rect[0] = u;
        if (v < rect[1]) rect[1] = v;
        if (u > rect[2]) rect[2] = u;
        if (v > rect[3]) rect[3] = v;
        const float vertex[16] = {quad->position[i][0], quad->position[i][1], quad->z,
            0,0,1, 1,1,1,1, u,v, 0,0,0,0};
        memcpy(rt_ui.vertices[first + i], vertex, sizeof vertex);
    }
    for (unsigned i = 0; i < 4; ++i) memcpy(rt_ui.rects[first + i], rect, sizeof rect);
}

/* RPCs may borrow their stack arguments because the producer waits for the
 * command before returning. The owning call has exclusive access in order. */
static void rt_call(void (*function)(void *), void *argument) {
    ++rt.barriers;
    RtCall *call = rt_append(RT_CALL, sizeof *call);
    *call = (RtCall){function, argument};
    gxm_render_thread_drain();
}

int smbita_gxm_render_thread_owner(void) {
    return rt_enabled && sceKernelGetThreadId() == rt_owner;
}

int smbita_gxm_rt_shapes_enabled(void) {
    return rt_enabled && rt.replay_enabled && (rt.game_play || rt.game_ready || rt.author_play) && !rt.texture_batch;
}

int smbita_gxm_render_thread_log(const char *line, size_t length) {
    if (!rt_on_producer()) return 0;
    if (length >= SMBITA_FRAME_LOG_ROW) length = SMBITA_FRAME_LOG_ROW - 1;
    char *message = rt_append(RT_LOG, length + 1);
    memcpy(message, line, length);
    message[length] = '\0';
    return 1;
}

static void rt_consume_draw(const RtDraw *packet) {
    if (packet->resident && !packet->arena_vertices && packet->generation != gxm.static_vbo_generation) {
        gxm_fail("render arena static VBO generation", -1);
        return;
    }
    const float *vertices = packet->resident ? packet->resident : (const float *)packet->data;
    const float *rects = packet->has_rects ? (const void *)(packet->data +
        (packet->resident ? 0 : packet->vertices * 64u)) : NULL;
    GxDrawCall draw = { .prim = packet->primitive, .verts = vertices,
        .nverts = (int)packet->vertices, .rects = rects, .dc = &rt_render.constants.draw, .tc = &rt_render.constants.tev,
        .tc_serial = packet->serial, .depth_clamp = packet->clamp, .no_cull = packet->no_cull };
    rt_draw_textures = rt_render.textures;
    rt_draw_descriptors = rt_render.descriptors;
    rt_actor_reference = packet->actor;
    rt_particle_hint = packet->particle;
    rt_shader_serial = packet->shader_serial;
    rt_projection_serial = packet->projection;
    rt_lighting_serial = packet->lighting;
    rt_fog_serial = packet->fog;
    rt_texmtx2_mask = packet->texmtx2;
    rt_specular_coords = packet->specular_coords;
    rt_core_tev = packet->core_tev ? draw.tc : NULL;
    gxm_draw(&draw);
    rt_draw_descriptors = NULL;
    rt_draw_textures = NULL;
    rt_core_tev = NULL;
}

void rt_before_present_log(uint64_t now, uint64_t swap) {
    SmbitaFrameHitch frame = {.frame = gxm.prof_frames, .stage = hitch_scene.stage,
        .gap = hitch_scene.last_present ? now - hitch_scene.last_present : 0, .swap = swap,
        .shader = smbita_hitch_take(LOAD_SHADER_COMPILE)};
    hitch_scene.last_present = now;
    if (rt_enabled) {
        const RtPresent *packet = rt_submitted_frame;
        if (!packet) return;
        frame.producer_gap = packet->producer_gap;
        frame.iso = packet->iso;
        frame.wait = packet->wait;
        frame.core0 = packet->active;
        frame.core1 = rt_stats.active + now - rt_stats.segment;
        if (!smbita_load_prof_disabled) rt_stats.total_core1 += frame.core1;
        rt_stats.active = 0;
        rt_stats.segment = now;
    } else {
        frame.iso = smbita_hitch_take(LOAD_ISO);
        const uint64_t idle = swap + smbita_hitch_take(LOAD_PACING);
        frame.core0 = frame.gap > idle ? frame.gap - idle : 0;
    }
    if (frame.frame > 1 && (frame.gap > 35000 || frame.producer_gap > 35000))
        smbita_hitch_record(frame, hitch_scene.main, hitch_scene.sub);
}

size_t rt_format_metrics(char *line, size_t capacity) {
    double divisor = 1000.0 * (rt_stats.frames ? rt_stats.frames : 1);
    int n = snprintf(line, capacity, " core0_ms=%.2f core1_ms=%.2f rt_wait_ms=%.2f rt_barriers=%u rt_arena_kib=%u rt_vertex_kib=%u rt_overflow=%u rt_deform=%u rt_deform_capture=%u rt_capture_max=%u",
                     rt_stats.total_core0 / divisor, rt_stats.total_core1 / divisor,
                     rt_stats.total_wait / divisor, rt_stats.barriers, rt_stats.peak_bytes / 1024u,
                     rt_stats.peak_vertex_bytes / 1024u, rt_stats.overflow, rt_deform_replays,
                     rt_deform_captures, rt_stats.peak_captures);
    rt_stats.total_core0 = rt_stats.total_core1 = rt_stats.total_wait = 0;
    rt_stats.frames = rt_stats.barriers = rt_stats.peak_bytes = rt_stats.peak_vertex_bytes = rt_stats.overflow = 0;
    rt_deform_replays = rt_deform_captures = 0;
    rt_stats.peak_captures = 0;
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}

static void rt_consume(const RtHeader *header) {
    const void *payload = (const unsigned char *)header + rt_align(sizeof *header);
    const RtInts *args = payload;
    if (header->op != RT_UI_QUAD) rt_ui_flush();
    switch (header->op) {
    case RT_CALL: {
        const RtCall *call = payload;
        call->function(call->argument);
        atomic_store_explicit(&rt.tex_generation, zgx.tex_gen, memory_order_release);
        break;
    }
    case RT_BEGIN: gxm_begin_frame(); break;
    case RT_PRESENT: {
        const RtPresent *present = payload;
        smbita_load_prof_receive(&present->profile);
        ++rt_stats.frames;
        rt_stats.total_core0 += present->active;
        rt_stats.total_wait += present->wait;
        rt_stats.barriers += present->barriers;
        rt_stats.overflow += present->overflow;
        if (present->bytes > rt_stats.peak_bytes) rt_stats.peak_bytes = present->bytes;
        if (present->vertex_bytes > rt_stats.peak_vertex_bytes) rt_stats.peak_vertex_bytes = present->vertex_bytes;
        if (present->captures > rt_stats.peak_captures) rt_stats.peak_captures = present->captures;
        rt_present_drains_static = present->static_full;
        rt_submitted_frame = present;
        gxm_present();
        rt_submitted_frame = NULL;
        if (present->vertex_slab)
            atomic_store_explicit(&rt.vertex_slabs[present->vertex_slab - 1].busy, 0, memory_order_release);
        atomic_store_explicit(&rt.completed_frames, present->frame_number, memory_order_release);
        rt_present_drains_static = 0;
        atomic_store_explicit(&rt.generation, gxm.static_vbo_generation, memory_order_release);
        atomic_store_explicit(&rt.tex_generation, zgx.tex_gen, memory_order_release);
        rt_stats.segment = sceKernelGetSystemTimeWide();
        break;
    }
    case RT_CLEAR: {
        const RtClear *clear = payload;
        const int box[4] = {clear->box.a, clear->box.b, clear->box.c, clear->box.d};
        gxm_clear(clear->has_rect ? box : NULL, clear->rgba, clear->z, clear->force);
        break;
    }
    case RT_VIEWPORT: gxm_viewport(args->a, args->b, args->c, args->d); break;
    case RT_SCISSOR: gxm_scissor(args->a, args->b, args->c, args->d); break;
    case RT_BLEND: gxm_blend(args->a, args->b, args->c, args->d); break;
    case RT_DEPTH: gxm_depth(args->a, args->b, args->c); break;
    case RT_CULL: gxm_cull(args->a); break;
    case RT_BIND: {
        const RtBind *bind = payload;
        GxmTexture *texture = bind->texture;
        if (texture && !texture->data) texture = NULL;
        rt_render.textures[bind->stage] = texture;
        if (texture)
            rt_render.descriptors[bind->stage] = bind->snapshot ? bind->descriptor : texture->gxm_tex;
        gxm_bind_tex(bind->stage, texture);
        break;
    }
    case RT_SAMPLER: {
        const RtSampler *sampler = payload;
        GxmTexture *texture = sampler->texture;
        if (!texture->data) break;
        if (sampler->wrap) {
            gxm_tex_wrap(texture, sampler->u, sampler->v);
            if (!texture->wrap_known) gxm_fail("render sampler wrap", -1);
        } else {
            gxm_tex_lod(texture, sampler->mip, sampler->min, sampler->mag,
                        sampler->lo, sampler->hi, sampler->bias, sampler->aniso);
        }
        for (unsigned i = 0; i < 8; ++i)
            if (rt_render.textures[i] == texture) rt_render.descriptors[i] = texture->gxm_tex;
        break;
    }
    case RT_TEX_CREATE: {
        const RtTextureUpload *upload = payload;
        GxmTexture *texture = upload->texture;
        GxmTexture *created = upload->host_prepared
            ? gxm_tex_create_prepared(&upload->prepared, upload->pixels, upload->u, upload->v)
            : gxm_tex_create((const uint32_t *)upload->pixels, upload->w, upload->h,
                             upload->u, upload->v, upload->mip);
        if (created) {
            /* The factory just linked this GPU resource. Keep its allocation
             * while publishing it through the producer's stable handle. */
            memcpy(texture, created, offsetof(GxmTexture, rt_sampler_pending));
            texture->next = created->next;
            gxm.textures = texture;
            free(created);
        } else gxm_fail("queued texture upload", -1);
        atomic_store_explicit(&texture->rt_upload_pending, 0, memory_order_release);
        break;
    }
    case RT_TEX_DESTROY: gxm_tex_destroy(*(GxmTexture *const *)payload); break;
    case RT_DRAW: rt_consume_draw(payload); break;
    case RT_STATIC_BOUNDS: static_bounds_store(payload); break;
    case RT_UI_QUAD: rt_ui_consume(payload); break;
    case RT_CONSTANTS: rt_delta_apply(&rt_render.constants, payload); break;
    case RT_ZGX_BEGIN: rt_zgx_start_worker(payload); break;
    case RT_ZGX_END: rt_zgx_finish_worker(payload); break;
    case RT_ZGX_REPLAY: rt_zgx_replay_worker(payload); break;
    case RT_ZGX_MODEL_REPLAY: rt_zgx_model_worker(payload); break;
    case RT_ZGX_DEFORM_DRAW: rt_zgx_deform_worker(payload); break;
    case RT_MAP_BEGIN: minimap_cache_begin(payload); break;
    case RT_MAP_END: minimap_cache_end(); break;
    case RT_MAP_BLIT: minimap_cache_blit(); break;
    case RT_WORLD_END: rt_raw_world_end(); break;
    case RT_BACKGROUND_BEGIN: rt_raw_background_begin(); break;
    case RT_BACKGROUND_END: rt_raw_background_end(); break;
    case RT_SCENE: {
        const RtScene *scene = payload;
        rt_raw_workload_probe_update(scene->stage, scene->theme, scene->main, scene->sub);
        break;
    }
    case RT_LOG: smbita_frame_log_submit(payload, strlen(payload)); break;
    default: abort();
    }
}

static int rt_worker(SceSize size, void *arg) {
    (void)size;
    (void)arg;
    while (sceKernelWaitSema(rt.pending, 1, NULL) >= 0) {
        if (atomic_load(&rt.quit)) break;
        RtSlot *slot = &rt.slots[rt.read];
        if (!atomic_load_explicit(&slot->published, memory_order_acquire)) abort();
        rt_stats.segment = sceKernelGetSystemTimeWide();
        for (size_t offset = 0; offset < slot->used;) {
            const RtHeader *cmd = (const void *)(slot->data + offset);
            rt_consume(cmd);
            offset += cmd->bytes;
        }
        rt_ui_flush();
        rt_stats.active += sceKernelGetSystemTimeWide() - rt_stats.segment;
        rt.read ^= 1u;
        atomic_store_explicit(&slot->published, 0, memory_order_release);
        sceKernelSignalSema(slot->free, 1);
    }
    return 0;
}

static void rt_release(void) {
    if (rt_owner >= 0) {
        atomic_store(&rt.quit, 1);
        sceKernelSignalSema(rt.pending, 1);
        sceKernelWaitThreadEnd(rt_owner, NULL, NULL);
        sceKernelDeleteThread(rt_owner);
    }
    for (unsigned i = 0; i < RT_SLOT_COUNT; ++i) {
        if (rt.slots[i].free >= 0) sceKernelDeleteSema(rt.slots[i].free);
        free(rt.slots[i].data);
        free(rt.vertex_slabs[i].data);
    }
    if (rt.pending >= 0) sceKernelDeleteSema(rt.pending);
    if (rt.producer_affinity > 0)
        sceKernelChangeThreadCpuAffinityMask(rt_producer, rt.producer_affinity);
    rt_producer = rt_owner = -1;
    rt_enabled = 0;
}

typedef struct { int w, h, msaa; bool vsync, ok; unsigned map_rate; } RtInit;
static void rt_init_call(void *data) {
    RtInit *a = data;
    a->ok = gxm_init(a->w, a->h, a->vsync, a->msaa);
    if (a->ok && a->map_rate && !minimap_cache_init()) a->map_rate = 0;
}

static bool rt_init(int w, int h, bool vsync, int msaa) {
    FILE *flag = smbita_open_setting("render_thread.txt");
    const int mode = flag ? fgetc(flag) : 0;
    if (flag) fclose(flag);
    if (mode != '1' && mode != '2' && mode != '3' && mode != '4' && mode != '5') return gxm_init(w, h, vsync, msaa);

    memset(&rt, 0, sizeof rt);
    memset(&rt_stats, 0, sizeof rt_stats);
    memset(&rt_render, 0, sizeof rt_render);
    rt.pending = -1;
    for (unsigned i = 0; i < RT_SLOT_COUNT; ++i) rt.slots[i].free = -1;
    atomic_init(&rt.quit, 0);
    atomic_init(&rt.generation, 0);
    atomic_init(&rt.tex_generation, 0);
    atomic_init(&rt.completed_frames, 0);
    for (unsigned i = 0; i < RT_WATER_BANKS; ++i) rt_water[i].valid = 0;
    FILE *fast = smbita_open_setting("core0_fast.txt");
    rt.producer_fast = mode == '4' && fast && fgetc(fast) == '1';
    if (fast) fclose(fast);
    core0_features = 0;
    if (rt.producer_fast) {
        FILE *features = smbita_open_setting("core0_next.txt");
        if (features) {
            if (fscanf(features, "%u", &core0_features) != 1 ||
                core0_features >= (SMBITA_CORE0_STORY_UI_ALPHA << 1)) core0_features = 0;
            fclose(features);
        }
    }
    rt.replay_enabled = mode == '5' ? 3 : mode == '4' ? 2 : mode == '3';
    rt_zgx_recording = -1;
    if (rt.replay_enabled) {
        for (unsigned i = 0; i < ZGX_SLOTS; ++i) {
            rt_tickets[i].key.shape = NULL;
            atomic_init(&rt_tickets[i].result, 0);
        }
    }
    rt.pending = sceKernelCreateSema("SMBITA GXM work", 0, 0, RT_SLOT_COUNT, NULL);
    if (rt.pending < 0) goto unavailable;
    for (unsigned i = 0; i < RT_SLOT_COUNT; ++i) {
        atomic_init(&rt.slots[i].published, 0);
        atomic_init(&rt.vertex_slabs[i].busy, 0);
        if (rt.producer_fast) rt.vertex_slabs[i].data = memalign(16, RT_VERTEX_BYTES);
        rt.slots[i].data = memalign(16, RT_ARENA_BYTES);
        rt.slots[i].free = sceKernelCreateSema("SMBITA GXM slot", 0, 1, 1, NULL);
        if (!rt.slots[i].data || rt.slots[i].free < 0) goto unavailable;
    }
    const int affinity = mode == '2' ? 0x40000 : 0x20000;
    rt_owner = sceKernelCreateThread("SMBITA GXM renderer", rt_worker, 0x80, 96 * 1024,
                                    0, affinity, NULL);
    if (rt_owner < 0) goto unavailable;
    if (sceKernelStartThread(rt_owner, 0, NULL) < 0) {
        sceKernelDeleteThread(rt_owner);
        rt_owner = -1;
        goto unavailable;
    }
    rt_producer = sceKernelGetThreadId();
    const int prior_affinity = sceKernelGetThreadCpuAffinityMask(rt_producer);
    const int pinned = sceKernelChangeThreadCpuAffinityMask(rt_producer, 0x10000);
    if (pinned < 0) goto unavailable;
    rt.producer_affinity = prior_affinity;
    rt_enabled = 1;
    g_smbita_prof_sample = 0;
    FILE *map_flag = smbita_open_setting("minimap_hz.txt");
    unsigned map_rate = 0;
    if (map_flag) {
        if (fscanf(map_flag, "%u", &map_rate) != 1 || (map_rate != 20 && map_rate != 30)) map_rate = 0;
        fclose(map_flag);
    }
    RtInit init = {.w = w, .h = h, .msaa = msaa, .vsync = vsync, .map_rate = map_rate};
    rt_call(rt_init_call, &init);
    if (!init.ok) {
        rt_release();
        return false;
    }
    rt.static_base = (uintptr_t)gxm.static_vbo.ptr;
    rt.map_period = init.map_rate ? 60 / init.map_rate : 0;
    if (rt.map_period && gxm.report) fprintf(gxm.report, "GXM textured minimap cache %u Hz\n", init.map_rate);
    rt.background_prefix = rt_raw_background_enabled();
    rt.whole_scene = background.enabled && background.whole_scene;
    rt.menu_dim = diagnostic.mode == DIAG_NO_MENU_DIM;
    atomic_store(&rt.generation, gxm.static_vbo_generation);
    rt.began = sceKernelGetSystemTimeWide();
    rt.wait = rt.bytes = rt.vertex_bytes = rt.barriers = rt.overflow = 0;
    if (gxm.report) fprintf(gxm.report, "GXM render thread affinity 0x%x, game affinity 0x10000, delta state; native replay=%u features=%u\n",
                            affinity, rt.replay_enabled, core0_features);
    return true;

unavailable:
    rt_release();
    if (gxm.report) fputs("GXM render thread unavailable\n", gxm.report);
    return gxm_init(w, h, vsync, msaa);
}

static void rt_shutdown_call(void *unused) { (void)unused; gxm_shutdown(); }
static void rt_shutdown(void) {
    smbita_wave_jobs_stop();
    if (!rt_enabled) { gxm_shutdown(); return; }
    rt_call(rt_shutdown_call, NULL);
    rt_release();
}

void smbita_gxm_finish_diagnostics(FILE *log) {
    gxm_render_thread_drain();
    gxm_dump_runtime_errors(log);
    smbita_hitch_dump(log);
}

static void rt_begin(void) {
    if (!rt_enabled) { gxm_begin_frame(); return; }
    rt_append(RT_BEGIN, 0);
}

static void rt_present(void) {
    if (!rt_enabled) { gxm_present(); return; }
    ++rt.frame_number;
    smbita_core0_audit_end();
    if (smbita_core0_audit && ++rt.next_frames % 30 == 0) {
        char row[344];
        int n = snprintf(row, sizeof row,
            "NEXT_ZGX frame=%u stage=%d full=%u pending=%u ambient=%u custom=%u specular=%u reject=%u/%u/%u/%u/%u/%u/%u/%u wave_vertices=%u wave_candidates=%u wave_max_strip=%u",
            rt.next_frames, rt.stage, rt.replay_full, rt.replay_pending, rt.replay_ambient, rt.replay_custom,
            rt.specular_hits, rt.replay_reject[1], rt.replay_reject[2], rt.replay_reject[3],
            rt.replay_reject[4], rt.replay_reject[5], rt.replay_reject[6], rt.replay_reject[7],
            rt.replay_reject[8], smbita_wave_vertices, smbita_wave_candidates, smbita_wave_max_strip);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        memset(rt.replay_reject, 0, sizeof rt.replay_reject);
        rt.replay_full = rt.replay_pending = rt.replay_ambient = rt.replay_custom = rt.specular_hits = 0;
        smbita_wave_vertices = smbita_wave_candidates = smbita_wave_max_strip = 0;
    }
    if (rt.producer_fast && smbita_load_prof_enabled && ++rt.copy_frames % 30 == 0) {
        char row[152];
        int n = snprintf(row, sizeof row,
            "CORE0_VERTICES frame=%u stage=%d direct=%u copied=%u ui_quads=%u water_cached=%u",
            rt.copy_frames, rt.stage, rt.direct_bytes, rt.copied_bytes, rt.ui_quads, rt.water_cached_bytes);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        rt.direct_bytes = rt.copied_bytes = 0;
        rt.ui_quads = rt.water_cached_bytes = 0;
    }
    if (smbita_load_prof_enabled && rt.map_period && ++rt.map_frames % 30 == 0) {
        char row[160];
        int n = snprintf(row, sizeof row, "MAP_CACHE frame=%u stage=%d refresh=%u reuse=%u defer=%u overlap=%u",
            rt.map_frames, rt.stage, rt.map_refreshes, rt.map_reuses, rt.map_defers, rt.map_overlaps);
        if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        rt.map_refreshes = rt.map_reuses = rt.map_defers = rt.map_overlaps = 0;
    }
    RtPresent *packet = rt_append(RT_PRESENT, sizeof *packet);
    smbita_load_prof_take(&packet->profile);
    const uint64_t now = sceKernelGetSystemTimeWide();
    const uint64_t elapsed = now - rt.began;
    packet->wait = rt.wait;
    packet->producer_gap = elapsed;
    packet->iso = smbita_hitch_take(LOAD_ISO);
    const uint64_t idle = rt.wait + smbita_hitch_take(LOAD_PACING);
    packet->active = elapsed > idle ? elapsed - idle : 0;
    packet->bytes = rt.bytes;
    packet->vertex_bytes = rt.vertex_bytes;
    packet->overflow = rt.overflow;
    packet->barriers = rt.barriers;
    packet->captures = rt.captures_this_frame;
    rt.captures_this_frame = 0;
    rt.static_full |= atomic_load_explicit(&gxm.static_vbo_full, memory_order_relaxed);
    packet->static_full = rt.static_full;
    packet->frame_number = rt.frame_number;
    packet->vertex_slab = rt.vertex_used ? rt.vertex_index + 1 : 0;
    if (packet->vertex_slab)
        atomic_store_explicit(&rt.vertex_slabs[rt.vertex_index].busy, 1, memory_order_relaxed);
    rt_publish();
    rt.vertex_index ^= 1;
    rt.vertex_used = 0;
    rt.world_ended = 0;
    const int barrier = rt.static_full || rt.stage_barrier;
    rt.wait = rt.bytes = rt.vertex_bytes = rt.barriers = rt.overflow = 0;
    rt.began = now;
    if (barrier) {
        gxm_render_thread_drain();
        rt.static_full = 0;
    }
}

static void rt_viewport(int x, int y, int w, int h) {
    if (!rt_enabled) { gxm_viewport(x,y,w,h); return; }
    rt.raster.viewport = (RtInts){x,y,w,h}; rt.raster.valid |= RT_VP;
    *(RtInts *)rt_append(RT_VIEWPORT, sizeof(RtInts)) = rt.raster.viewport;
}
static void rt_scissor(int x, int y, int w, int h) {
    if (!rt_enabled) { gxm_scissor(x,y,w,h); return; }
    rt.raster.scissor = (RtInts){x,y,w,h}; rt.raster.valid |= RT_SC;
    *(RtInts *)rt_append(RT_SCISSOR, sizeof(RtInts)) = rt.raster.scissor;
}
static void rt_blend(int type, int src, int dst, int op) {
    if (!rt_enabled) { gxm_blend(type,src,dst,op); return; }
    rt.raster.blend = (RtInts){type,src,dst,op}; rt.raster.valid |= RT_BL;
    *(RtInts *)rt_append(RT_BLEND, sizeof(RtInts)) = rt.raster.blend;
}
static void rt_depth(int compare, int func, int update) {
    if (!rt_enabled) { gxm_depth(compare,func,update); return; }
    rt.raster.depth = (RtInts){compare,func,update,0}; rt.raster.valid |= RT_DP;
    *(RtInts *)rt_append(RT_DEPTH, sizeof(RtInts)) = rt.raster.depth;
}
static void rt_cull(int mode) {
    if (!rt_enabled) { gxm_cull(mode); return; }
    rt.raster.cull = mode; rt.raster.valid |= RT_CU;
    *(RtInts *)rt_append(RT_CULL, sizeof(RtInts)) = (RtInts){mode,0,0,0};
}
static void rt_clear(const int *rect, uint32_t rgba, float z, int force) {
    if (!rt_enabled) { gxm_clear(rect,rgba,z,force); return; }
    RtClear *clear = rt_append(RT_CLEAR, sizeof *clear);
    *clear = (RtClear){.rgba=rgba,.z=z,.force=force,.has_rect=rect!=NULL};
    if (rect) clear->box = (RtInts){rect[0],rect[1],rect[2],rect[3]};
}
static void rt_record_bind(int stage, GxmTexture *texture) {
    rt.bound[stage] = texture;
    RtBind *bind = rt_append(RT_BIND, sizeof *bind);
    *bind = (RtBind){.stage=stage,.texture=texture};
    if (texture && !texture->rt_async_handle && !texture->rt_sampler_pending) {
        bind->snapshot = 1;
        bind->descriptor = texture->gxm_tex;
    }
}

static void rt_bind(int stage, void *texture) {
    if (!rt_enabled) { gxm_bind_tex(stage,texture); return; }
    if (stage < 0 || stage > 7 || rt.bound[stage] == texture) return;
    rt_record_bind(stage, texture);
}

static void rt_rebind_texture(GxmTexture *texture) {
    if (!rt_enabled || !texture) return;
    for (unsigned i = 0; i < 8; ++i)
        if (rt.bound[i] == texture) rt_record_bind(i, texture);
}

static void rt_emit_constants(const GxDrawCall *draw, unsigned stages, unsigned ind,
                              uint64_t mask, unsigned bytes) {
    if (!mask) return;
    RtDelta *command = rt_append(RT_CONSTANTS, offsetof(RtDelta, data) + bytes);
    command->mask = mask;
    command->stages = stages;
    command->ind_stages = ind;
    unsigned char *dest = command->data;
    unsigned char *shadow = (unsigned char *)&rt.constants;
    for (; mask; mask &= mask - 1u) {
        const RtField *field = rt_fields + __builtin_ctzll(mask);
        const unsigned size = rt_field_size(field, stages, ind);
        const unsigned char *source = rt_field_source(draw->dc, draw->tc, field);
        memcpy(dest, source, size);
        memcpy(shadow + field->offset, source, size);
        dest += size;
    }
}

static void rt_record_ui_constants(const GxDrawCall *draw) {
    rt.live_proj_serial = rt.live_fog_serial = 0;
    const GxDrawConsts *dc = draw->dc;
    /* A simple UI program has no normal matrix, lighting, or TEV-stage
     * tables. Preserve its draw key and keep the shared delta shadow valid
     * so the next 3D draw can restore fields the UI actually changed. */
    uint32_t fields = (1u << RT_DRAW_PROJ) | (1u << RT_DRAW_MV) |
        (1u << RT_DRAW_MODE) | (1u << RT_DRAW_TG) | (1u << RT_DRAW_TG2) |
        (1u << RT_DRAW_ACMP) | (1u << RT_DRAW_FOG);
    if (dc->mode[2]) {
        fields |= 1u << RT_DRAW_TEXMTX0;
        if (dc->mode[1]) fields |= (1u << RT_DRAW_TEV_C0) | (1u << RT_DRAW_TEV_C1);
        if (dc->mode[3] && draw->rects) fields |= 1u << RT_DRAW_EFB_SCALE;
    }
    if (dc->fog[0] >= 0.5f) fields |= 1u << RT_DRAW_FOG_COLOR;
    const unsigned char *shadow = (const unsigned char *)&rt.constants.draw;
    const unsigned char *source = (const unsigned char *)dc;
    uint32_t changed = 0;
    unsigned bytes = 0;
    for (; fields; fields &= fields - 1u) {
        unsigned index = __builtin_ctz(fields);
        const RtField *field = rt_fields + index;
        if (memcmp(shadow + field->offset, source + field->offset, field->bytes)) {
            changed |= 1u << index;
            bytes += field->bytes;
        }
    }
    rt_emit_constants(draw, 0, 0, changed, bytes);
}

static void rt_record_constants(const GxDrawCall *draw, int live_only) {
    const GxDrawConsts *dc = draw->dc;
    const GxTevConsts *tc = draw->tc;
    if (live_only) {
        const int core = &g_smbita_core_draw_constants && dc == g_smbita_core_draw_constants &&
                         &g_smbita_core_tev_constants && tc == g_smbita_core_tev_constants;
        const unsigned ps = core && &g_smbita_projection_serial ? g_smbita_projection_serial : 0;
        const unsigned fs = core && &g_smbita_fog_serial ? g_smbita_fog_serial : 0;
        const unsigned ls = core && &g_smbita_lighting_serial ? g_smbita_lighting_serial : 0;
        const int draw_same = ps && fs && rt.live_proj_serial == ps && rt.live_fog_serial == fs &&
            !memcmp(rt.constants.draw.fog, dc->fog, sizeof dc->fog) &&
            !memcmp(rt.constants.draw.efb_scale, dc->efb_scale, sizeof dc->efb_scale);
        const int lights_same = live_only < 2 || (ls && rt.live_light_serial == ls);
        if (draw_same && lights_same) return;
        static const uint8_t live_indices[9] = {
            RT_DRAW_PROJ, RT_DRAW_FOG, RT_DRAW_FOG_COLOR, RT_DRAW_EFB_SCALE,
            RT_TEV_LPOS, RT_TEV_LPOS + 1, RT_TEV_LPOS + 2, RT_TEV_LPOS + 3, RT_TEV_LPOS + 4
        };
        const unsigned start = draw_same ? 4u : 0u;
        const unsigned end = lights_same ? 4u : 9u;
        unsigned char *shadow = (unsigned char *)&rt.constants;
        uint64_t mask = 0;
        unsigned bytes = 0;
        for (unsigned k = start; k < end; ++k) {
            const unsigned i = live_indices[k];
            const RtField *field = rt_fields + i;
            const unsigned char *source = rt_field_source(dc, tc, field);
            if (memcmp(shadow + field->offset, source, field->bytes)) {
                mask |= UINT64_C(1) << i;
                bytes += field->bytes;
            }
        }
        rt_emit_constants(draw, 0, 0, mask, bytes);
        if (!draw_same) {
            rt.live_proj_serial = ps;
            rt.live_fog_serial = fs;
        }
        if (live_only == 2 && !lights_same) rt.live_light_serial = ls;
        return;
    }
    const int gx = dc->mode[0] && !dc->mode[1];
    const unsigned stages = !gx ? 0 : tc->misc[0] < 1 ? 1 : tc->misc[0] > 8 ? 8 : tc->misc[0];
    const unsigned ind = !gx || !tc->misc[1] || tc->misc[2] < 0 ? 0 : tc->misc[2] > 4 ? 4 : tc->misc[2];
    unsigned coords = 1;
    for (unsigned i = 0; i < stages; ++i)
        if ((unsigned)tc->ord[i][0] < 8u) coords |= 1u << tc->ord[i][0];
    for (unsigned i = 0; i < ind; ++i)
        if ((unsigned)tc->iord[i][0] < 8u) coords |= 1u << tc->iord[i][0];
    const unsigned post = coords & (unsigned)dc->tg2[0];
    unsigned char *shadow = (unsigned char *)&rt.constants;
    uint64_t mask = 0;
    unsigned bytes = 0;
    for (unsigned i = 0; i < RT_FIELDS; ++i) {
        const RtField *field = rt_fields + i;
        if ((field->kind == RT_TEXMTX && !(coords & (1u << field->coord))) ||
            (field->kind == RT_POSTMTX && !(post & (1u << field->coord)))) continue;
        const unsigned size = rt_field_size(field, stages, ind);
        const unsigned char *source = rt_field_source(dc, tc, field);
        if (size && memcmp(shadow + field->offset, source, size)) {
            mask |= UINT64_C(1) << i;
            bytes += size;
        }
    }
    rt_emit_constants(draw, stages, ind, mask, bytes);
    if (&g_smbita_core_draw_constants && dc == g_smbita_core_draw_constants &&
        &g_smbita_core_tev_constants && tc == g_smbita_core_tev_constants) {
        rt.live_proj_serial = &g_smbita_projection_serial ? g_smbita_projection_serial : 0;
        rt.live_fog_serial = &g_smbita_fog_serial ? g_smbita_fog_serial : 0;
        rt.live_light_serial = &g_smbita_lighting_serial ? g_smbita_lighting_serial : 0;
    } else {
        rt.live_proj_serial = rt.live_fog_serial = rt.live_light_serial = 0;
    }
}

enum { RT_ZGX_WAYS = 8 };
/* A crowded primary set must not force all remaining variants back through
 * GX. Give each mesh a second set, without evicting live worker tickets. */
static inline unsigned rt_zgx_slot(unsigned base, unsigned probe, const void *shape) {
    if (probe < RT_ZGX_WAYS) return base + probe;
    const unsigned hash = (unsigned)((uintptr_t)shape >> 2) * 2654435761u;
    unsigned other = (hash >> 20) & (ZGX_SLOTS - RT_ZGX_WAYS);
    if (other == base) other ^= RT_ZGX_WAYS;
    return other + probe - RT_ZGX_WAYS;
}
extern unsigned smbita_gx_zgx_matrix_mask(unsigned selector);

static unsigned rt_zgx_base(const RtZgxKey *key) {
    if (core0_features & 8u) {
        unsigned h = (unsigned)((uintptr_t)key->shape >> 2) ^
            (unsigned)(key->mode * 113u + key->fog * 31u + key->depth.b * 257u +
                       key->blend.a * 13u + key->deform_draws * 97u + key->specular * 67u);
        /* Spread variants of the same mesh over different buckets. */
        h ^= key->live_matrix * 7919u + key->light_mask * 241u +
             key->depth.c * 509u + key->blend.b * 701u + key->blend.c * 1031u;
        h ^= h >> 15;
        h *= 0x9e3779b1u;
        return (h >> 20) & (ZGX_SLOTS - RT_ZGX_WAYS);
    }
    const unsigned h = (unsigned)(((uintptr_t)key->shape >> 5) ^ ((uintptr_t)key->shape >> 16) ^
                            (key->mode * 7u) ^ (key->blend.a * 13u) ^ (key->fog * 31u));
    return h & (ZGX_SLOTS - RT_ZGX_WAYS);
}

static int rt_zgx_start_capture(const RtZgxKey *key, const float ambient[3], unsigned available) {
    const unsigned cap = rt.game_ready ? 128u : 6u;
    if ((rt.game_play || rt.game_ready || rt.author_play) && rt.captures_this_frame >= cap) return 0;
    ++rt.captures_this_frame;
    RtZgxTicket *ticket = &rt_tickets[available];
    if (memcmp(&ticket->key, key, sizeof *key)) ticket->attempts = 0;
    ticket->key = *key;
    ticket->capture_frame = rt.frame_number;
    ++ticket->attempts;
    memcpy(ticket->ambient, ambient, sizeof ticket->ambient);
    atomic_store_explicit(&ticket->result, RT_ZGX_PENDING, memory_order_relaxed);
    RtZgxBegin *command = rt_append(RT_ZGX_BEGIN, sizeof *command);
    command->key = *key;
    memcpy(command->ambient, ambient, sizeof command->ambient);
    zgx_shape_base_ambient(key->shape, command->base_amb);
    command->index = available;
    rt_zgx_expected = 0;
    rt_zgx_recording = (int)available;
    return -1;
}

/* Called before avdisp builds the material. A miss stays on the ordinary GX
 * path until every expected resident draw has been captured. */
int smbita_gxm_rt_variants_enabled(void) { return rt_enabled && rt.producer_fast; }

int smbita_gxm_rt_shape(const void *shape, const float ambient[3], unsigned lights, int attn,
                        unsigned mode, int fog_off, const float *custom, float alpha,
                        const float *post_mult, const float *post_add, unsigned specular,
                        const float *specular_light, void (*prepare_specular)(unsigned),
                        unsigned live_matrix) {
    if (!smbita_gxm_rt_shapes_enabled() || rt_zgx_recording >= 0 ||
        !shape || !smbita_gx_sync_live_state || !(rt.raster.valid & RT_DP) ||
        !rt.raster.depth.a || (!rt.producer_fast && (!rt.raster.depth.c || alpha != 1.0f))) return 0;

    const GxDrawConsts *dc;
    const GxTevConsts *tc;
    uint8_t fog;
    if (!smbita_gx_sync_live_state(&dc, &tc, 0, fog_off, &fog)) return 0;
    RtZgxKey key = {0};
    key.shape = shape;
    key.live_matrix = live_matrix;
    key.specular = specular;
    if (specular_light) memcpy(key.specular_light, specular_light, sizeof key.specular_light);
    if (post_mult) {
        key.material[0] = alpha;
        memcpy(key.material + 1, post_mult, 4 * sizeof(float));
        memcpy(key.material + 5, post_add, 4 * sizeof(float));
    }
    key.vbo_gen = atomic_load_explicit(&rt.generation, memory_order_acquire);
    key.tex_gen = atomic_load_explicit(&rt.tex_generation, memory_order_acquire);
    key.light_mask = lights;
    key.light_attn = attn;
    key.mode = mode;
    key.fog = fog;
    key.blend = rt.raster.blend;
    key.depth = rt.raster.depth;
    key.policy = STAGE_RENDER_SAFE_ALPHA;
    memcpy(key.acmp, dc->acmp, sizeof key.acmp);
    static uint16_t mru_slots[4];
    static unsigned mru_next;
    unsigned found = ZGX_SLOTS;
    for (unsigned m = 0; m < 4u; ++m) {
        const unsigned i = mru_slots[m];
        const RtZgxTicket *ticket = &rt_tickets[i];
        if (ticket->key.shape == shape && !memcmp(&ticket->key, &key, sizeof key)) {
            found = i;
            break;
        }
    }
    unsigned available = ZGX_SLOTS;
    if (found == ZGX_SLOTS) {
        const unsigned base = rt_zgx_base(&key);
        for (unsigned probe = 0; probe < RT_ZGX_WAYS * 2; ++probe) {
            const unsigned i = rt_zgx_slot(base, probe, key.shape);
            RtZgxTicket *ticket = &rt_tickets[i];
            if (!ticket->key.shape || ticket->key.tex_gen != key.tex_gen || ticket->key.vbo_gen != key.vbo_gen) {
                if (available == ZGX_SLOTS) available = i;
                continue;
            }
            if (ticket->key.shape != shape || memcmp(&ticket->key, &key, sizeof key)) continue;
            found = i;
            mru_slots[mru_next++ & 3u] = (uint16_t)i;
            break;
        }
    }
    if (found != ZGX_SLOTS) {
        const unsigned i = found;
        RtZgxTicket *ticket = &rt_tickets[i];
        const unsigned result = atomic_load_explicit(&ticket->result, memory_order_acquire);
        if (!(result & RT_ZGX_READY)) {
            const unsigned reason = result >> 8;
            /* The first pass may still be decoding into a transient stream.
             * Once the VBO is resident, replace only a completed rejected
             * ticket. Bound retries for permanently animated geometry. */
            if ((core0_features & 8u) && reason == 3 &&
                ticket->attempts < 3 && rt.frame_number - ticket->capture_frame >= 60)
                return rt_zgx_start_capture(&key, ambient, i);
            if (smbita_core0_audit) {
                if ((result & RT_ZGX_REJECTED) && reason < 9) ++rt.replay_reject[reason];
                else ++rt.replay_pending;
            }
            return 0;
        }
        if (!(result & RT_ZGX_AMBIENT) && memcmp(ticket->ambient, ambient, sizeof ticket->ambient)) {
            if (smbita_core0_audit) ++rt.replay_ambient;
            return 0;
        }

        if (specular) prepare_specular(specular);
        if (result & RT_ZGX_LIGHTS) smbita_gx_sync_live_state(&dc, &tc, 1, fog_off, &fog);
        GxDrawCall live = {.dc=dc,.tc=tc};
        rt_record_constants(&live, (result & RT_ZGX_LIGHTS) ? 2 : 1);
        const unsigned custom_count = custom ? 12u : 0;
        RtZgxReplay *command = rt_append(RT_ZGX_REPLAY,
            sizeof *command + (custom_count + (specular ? 64u : 0u)) * sizeof(float));
        if (smbita_graph_audit_armed) smbita_graph_audit_armed += ticket->draw_count;
        memcpy(command->mv, dc->mv, sizeof command->mv);
        memcpy(command->nrm, dc->nrm, sizeof command->nrm);
        memcpy(command->ambient, ambient, sizeof command->ambient);
        command->index = i;
        command->custom = custom != NULL;
        command->specular = specular;
        if (custom) memcpy(command->texmtx, custom, 12u * sizeof(float));
        if (specular) {
            smbita_gx_zgx_specular_matrices((float (*)[16])(command->texmtx + custom_count));
            if (smbita_core0_audit) ++rt.specular_hits;
        }
        return 1;
    }
    if (available == ZGX_SLOTS || (custom && (!rt.producer_fast || !live_matrix))) {
        if (smbita_core0_audit) {
            if (available == ZGX_SLOTS) ++rt.replay_full;
            else ++rt.replay_custom;
        }
        return 0;
    }

    return rt_zgx_start_capture(&key, ambient, available);
}

int smbita_gxm_rt_models_enabled(void) {
    return smbita_gxm_rt_shapes_enabled() && rt.replay_enabled >= 2;
}

static int rt_replay_model(const void *const *shapes, unsigned count, const float ambient[3],
                           unsigned lights, int attn, unsigned mode, int fog_off, int ordered,
                           float alpha, const float *post_mult, const float *post_add,
                           unsigned live_matrix, const float *custom,
                           unsigned specular, const float *specular_light, void (*prepare_specular)(unsigned)) {
    if (live_matrix && (!custom || !ordered || (live_matrix != 36 && live_matrix != 45))) return 0;
    if (specular && (!ordered || !prepare_specular)) return 0;
    if (!smbita_gxm_rt_models_enabled() || count < (ordered ? 1u : 2u) || count > RT_MODEL_SHAPES ||
        rt_zgx_recording >= 0 ||
        !smbita_gx_sync_live_state || !(rt.raster.valid & RT_DP) ||
        !rt.raster.depth.a || (!rt.raster.depth.c && !ordered)) return 0;

    const GxDrawConsts *dc;
    const GxTevConsts *tc;
    uint8_t fog;
    if (!smbita_gx_sync_live_state(&dc, &tc, 0, fog_off, &fog)) return 0;
    RtZgxKey key = {0};
    key.vbo_gen = atomic_load_explicit(&rt.generation, memory_order_acquire);
    key.tex_gen = atomic_load_explicit(&rt.tex_generation, memory_order_acquire);
    key.light_mask = lights;
    key.light_attn = attn;
    key.mode = mode;
    key.fog = fog;
    key.blend = rt.raster.blend;
    key.depth = rt.raster.depth;
    key.policy = STAGE_RENDER_SAFE_ALPHA;
    memcpy(key.acmp, dc->acmp, sizeof key.acmp);
    if (post_mult) {
        key.material[0] = alpha;
        memcpy(key.material + 1, post_mult, 4 * sizeof(float));
        memcpy(key.material + 5, post_add, 4 * sizeof(float));
    }
    key.live_matrix = live_matrix;
    key.specular = specular;
    if (specular_light) memcpy(key.specular_light, specular_light, sizeof key.specular_light);
    uint16_t slots[RT_MODEL_SHAPES];
    unsigned needs_lights = 0;
    static unsigned last_ordered_count;
    static uint16_t last_ordered_slots[RT_MODEL_SHAPES];
    const int remember = ordered && (count == 1 || (core0_features & SMBITA_CORE0_ORDERED_ITEMS));
    for (unsigned shape = 0; shape < count; ++shape) {
        key.shape = shapes[shape];
        unsigned found = ZGX_SLOTS;
        if (remember && count == last_ordered_count) {
            const unsigned previous = last_ordered_slots[shape];
            const RtZgxTicket *ticket = &rt_tickets[previous];
            if (!memcmp(&ticket->key, &key, sizeof key)) {
                const unsigned res = atomic_load_explicit(&ticket->result, memory_order_acquire);
                if ((res & RT_ZGX_READY) &&
                    ((res & RT_ZGX_AMBIENT) || !memcmp(ticket->ambient, ambient, sizeof ticket->ambient)))
                    found = previous;
            }
        }
        if (found == ZGX_SLOTS) {
            const unsigned base = rt_zgx_base(&key);
            for (unsigned probe = 0; probe < RT_ZGX_WAYS * 2; ++probe) {
                const unsigned i = rt_zgx_slot(base, probe, key.shape);
                const RtZgxTicket *ticket = &rt_tickets[i];
                if (ticket->key.shape != key.shape || memcmp(&ticket->key, &key, sizeof key)) continue;
                const unsigned res = atomic_load_explicit(&ticket->result, memory_order_acquire);
                if ((res & RT_ZGX_READY) &&
                    ((res & RT_ZGX_AMBIENT) || !memcmp(ticket->ambient, ambient, sizeof ticket->ambient))) {
                    found = i;
                    break;
                }
            }
        }
        if (found == ZGX_SLOTS) return 0;
        const unsigned result = atomic_load_explicit(&rt_tickets[found].result, memory_order_acquire);
        if (!(result & RT_ZGX_READY)) return 0;
        needs_lights |= result & RT_ZGX_LIGHTS;
        slots[shape] = found;
    }
    if (remember) {
        memcpy(last_ordered_slots, slots, count * sizeof slots[0]);
        last_ordered_count = count;
    }
    if (specular) prepare_specular(specular);
    if (needs_lights) smbita_gx_sync_live_state(&dc, &tc, 1, fog_off, &fog);
    const GxDrawCall live = {.dc=dc,.tc=tc};
    rt_record_constants(&live, needs_lights ? 2 : 1);
    const unsigned index_bytes = (count * sizeof slots[0] + 3u) & ~3u;
    const unsigned custom_bytes = live_matrix ? 12u * sizeof(float) : 0u;
    const unsigned spec_bytes = specular ? 64u * sizeof(float) : 0u;
    RtZgxModel *command = rt_append(RT_ZGX_MODEL_REPLAY, sizeof *command + index_bytes +
                                  custom_bytes + spec_bytes);
    if (smbita_graph_audit_armed)
        for (unsigned i = 0; i < count; ++i) smbita_graph_audit_armed += rt_tickets[slots[i]].draw_count;
    memcpy(command->mv, dc->mv, sizeof command->mv);
    memcpy(command->nrm, dc->nrm, sizeof command->nrm);
    memcpy(command->ambient, ambient, sizeof command->ambient);
    command->count = count;
    command->ordered = ordered;
    command->live_matrix = live_matrix;
    command->specular = specular;
    if (live_matrix) memcpy((uint8_t *)command->indices + index_bytes, custom, custom_bytes);
    if (specular) {
        smbita_gx_zgx_specular_matrices((float (*)[16])((uint8_t *)command->indices + index_bytes + custom_bytes));
        if (smbita_core0_audit) ++rt.specular_hits;
    }
    memcpy(command->indices, slots, count * sizeof slots[0]);
    return 1;
}

int smbita_gxm_rt_model(const void *const *shapes, unsigned count, const float ambient[3],
                        unsigned lights, int attn, unsigned mode, int fog_off) {
    return rt_replay_model(shapes, count, ambient, lights, attn, mode, fog_off, 0, 1.0f, NULL, NULL, 0, NULL, 0, NULL, NULL);
}

int smbita_gxm_rt_ordered_model(const void *const *shapes, unsigned count, const float ambient[3],
                                unsigned lights, int attn, unsigned mode, int fog_off, float alpha,
                                const float *post_mult, const float *post_add,
                                unsigned live_matrix, const float *custom,
                                unsigned specular, const float *specular_light,
                                void (*prepare_specular)(unsigned)) {
    if (!rt.producer_fast) return 0;
    return rt_replay_model(shapes, count, ambient, lights, attn, mode, fog_off, 1, alpha, post_mult, post_add,
                           live_matrix, custom, specular, specular_light, prepare_specular);
}

static struct {
    float mv[16], nrm[16], ambient[3];
    unsigned index;
} rt_deform_plan;

int smbita_gxm_rt_deform(const void *shape, const unsigned *vertices, unsigned count,
                        const float ambient[3], unsigned lights, int attn, unsigned mode, int fog_off) {
    if (!smbita_gxm_rt_models_enabled() || rt.replay_enabled != 2 || !shape || !count || count > 2 || rt_zgx_recording >= 0 ||
        !smbita_gx_sync_live_state || !(rt.raster.valid & RT_DP) || !rt.raster.depth.a) return 0;

    const GxDrawConsts *dc;
    const GxTevConsts *tc;
    uint8_t fog;
    if (!smbita_gx_sync_live_state(&dc, &tc, 0, fog_off, &fog)) return 0;
    RtZgxKey key = {0};
    key.shape = shape;
    key.vbo_gen = atomic_load_explicit(&rt.generation, memory_order_acquire);
    key.tex_gen = atomic_load_explicit(&rt.tex_generation, memory_order_acquire);
    key.light_mask = lights;
    key.light_attn = attn;
    key.mode = mode;
    key.fog = fog;
    key.deform_draws = count;
    key.blend = rt.raster.blend;
    key.depth = rt.raster.depth;
    key.policy = &g_smbita_actor_reference && g_smbita_actor_reference
        ? STAGE_RENDER_NORMAL : STAGE_RENDER_SAFE_ALPHA;
    memcpy(key.acmp, dc->acmp, sizeof key.acmp);

    const unsigned base = rt_zgx_base(&key);
    unsigned available = ZGX_SLOTS;
    for (unsigned probe = 0; probe < RT_ZGX_WAYS * 2; ++probe) {
        const unsigned i = rt_zgx_slot(base, probe, key.shape);
        RtZgxTicket *ticket = &rt_tickets[i];
        if (!ticket->key.shape || ticket->key.tex_gen != key.tex_gen || ticket->key.vbo_gen != key.vbo_gen) {
            if (available == ZGX_SLOTS) available = i;
            continue;
        }
        if (memcmp(&ticket->key, &key, sizeof key)) continue;
        const unsigned result = atomic_load_explicit(&ticket->result, memory_order_acquire);
        if (!(result & RT_ZGX_READY) || memcmp(vertices, ticket->vertices, count * sizeof vertices[0]) ||
            (!(result & RT_ZGX_AMBIENT) && memcmp(ticket->ambient, ambient, sizeof ticket->ambient))) return 0;
        if (result & RT_ZGX_LIGHTS) smbita_gx_sync_live_state(&dc, &tc, 1, fog_off, &fog);
        GxDrawCall live = {.dc=dc,.tc=tc};
        rt_record_constants(&live, (result & RT_ZGX_LIGHTS) ? 2 : 1);
        memcpy(rt_deform_plan.mv, dc->mv, sizeof rt_deform_plan.mv);
        memcpy(rt_deform_plan.nrm, dc->nrm, sizeof rt_deform_plan.nrm);
        memcpy(rt_deform_plan.ambient, ambient, sizeof rt_deform_plan.ambient);
        rt_deform_plan.index = i;
        return 1;
    }
    return available == ZGX_SLOTS ? 0 : rt_zgx_start_capture(&key, ambient, available);
}

float *smbita_gxm_rt_deform_reserve(unsigned draw, unsigned vertices) {
    if (smbita_graph_audit_armed) ++smbita_graph_audit_armed;
    const size_t bytes = (size_t)vertices * 64u;
    RtZgxDeform *command = rt_append(RT_ZGX_DEFORM_DRAW, sizeof *command + bytes);
    command->index = rt_deform_plan.index;
    command->draw = draw;
    command->vertices = vertices;
    memcpy(command->mv, rt_deform_plan.mv, sizeof command->mv);
    memcpy(command->nrm, rt_deform_plan.nrm, sizeof command->nrm);
    memcpy(command->ambient, rt_deform_plan.ambient, sizeof command->ambient);
    rt.vertex_bytes += (unsigned)bytes;
    rt.direct_bytes += (unsigned)bytes;
    smbita_core0_audit_stream(0, (unsigned)bytes, 1);
    return command->data;
}

void rt_zgx_finish_capture(void) {
    if (rt_zgx_recording < 0) return;
    render_end_frame();
    RtZgxEnd *command = rt_append(RT_ZGX_END, sizeof *command);
    *command = (RtZgxEnd){(unsigned)rt_zgx_recording, rt_zgx_expected};
    rt_zgx_recording = -1;
}

static void rt_draw_call(void *arg) { rt_consume_draw(arg); }
static void rt_draw(const GxDrawCall *draw) {
    if (!rt_enabled) { gxm_draw(draw); return; }
    if (!draw || !draw->dc || !draw->tc || !draw->verts || draw->nverts <= 0 ||
        draw->nverts > GX_MAX_BATCH_VERTS) return;
    if (smbita_graph_audit_armed) ++smbita_graph_audit_armed;
    const uint64_t hud_start = smbita_hud_probe_clock();
    const uintptr_t source = (uintptr_t)draw->verts;
    const size_t vertices = (size_t)draw->nverts * 64u;
    const int resident = source >= rt.static_base && source - rt.static_base < STATIC_VBO_BYTES &&
        vertices <= STATIC_VBO_BYTES - (source - rt.static_base);
    const int water = !resident && (core0_features & 2048u) && rt_has_water_verts(draw->verts, vertices);
    const int borrowed = !resident && (water || rt_has_verts(draw->verts, vertices));
    const size_t vertex_bytes = resident || borrowed ? 0 : vertices;
    const size_t rect_bytes = draw->rects ? (size_t)draw->nverts * 16u : 0;
    const size_t size = sizeof(RtDraw) + vertex_bytes + rect_bytes;
    const int spill = size + 32u > RT_ARENA_BYTES;
    if ((core0_features & 64u) && draw->prim == GXD_QUADS &&
        (!draw->dc->mode[0] || draw->dc->mode[1]) && rt_zgx_recording < 0)
        rt_record_ui_constants(draw);
    else
        rt_record_constants(draw, 0);
    RtDraw *packet = spill ? memalign(16, size) : rt_append(RT_DRAW, size);
    if (!packet) abort();
    if (borrowed && !water) {
        rt.bytes += (unsigned)vertices;
        rt.direct_bytes += (unsigned)vertices;
    }
    if (water) rt.water_cached_bytes += (unsigned)vertices;
    rt.copied_bytes += (unsigned)(vertex_bytes + rect_bytes);
    rt.vertex_bytes += (unsigned)((resident || water ? 0 : vertices) + rect_bytes);
    if (!resident) {
        smbita_core0_audit_stream(draw->prim, (unsigned)(vertices + rect_bytes), 0);
        if (smbita_water_stream_sample()) smbita_water_stream_note((unsigned)(vertices + rect_bytes));
    }
    packet->resident = resident || borrowed ? draw->verts : NULL;
    packet->arena_vertices = borrowed;
    packet->generation = atomic_load_explicit(&rt.generation, memory_order_acquire);
    packet->vertices = (unsigned)draw->nverts;
    packet->primitive = draw->prim;
    packet->serial = draw->tc_serial;
    packet->core_tev = &g_smbita_core_tev_constants && draw->tc == g_smbita_core_tev_constants;
    packet->shader_serial = packet->core_tev && &g_smbita_shader_structure_serial
        ? g_smbita_shader_structure_serial : draw->tc_serial;
    const int core_uniforms = packet->core_tev && &g_smbita_core_draw_constants &&
        draw->dc == g_smbita_core_draw_constants;
    packet->projection = core_uniforms && &g_smbita_projection_serial ? g_smbita_projection_serial : 0;
    packet->lighting = core_uniforms && &g_smbita_lighting_serial ? g_smbita_lighting_serial : 0;
    packet->fog = core_uniforms && &g_smbita_fog_serial ? g_smbita_fog_serial : 0;
    packet->has_rects = draw->rects != NULL;
    packet->clamp = draw->depth_clamp;
    packet->no_cull = draw->no_cull;
    packet->actor = &g_smbita_actor_reference && g_smbita_actor_reference;
    packet->particle = &g_smbita_particle_hint && g_smbita_particle_hint;
    packet->texmtx2 = 0;
    packet->specular_coords = 0;
    if (rt_zgx_recording >= 0) {
        ++rt_zgx_expected;
        /* Record the *coordinate* routing during GX capture. Replay replaces
         * just these uniforms with the current scrolling or projection matrix. */
        unsigned selector = rt_tickets[rt_zgx_recording].key.live_matrix;
        if (selector) packet->texmtx2 = smbita_gx_zgx_matrix_mask(selector);
        if (rt_tickets[rt_zgx_recording].key.specular)
            packet->specular_coords = smbita_gx_zgx_specular_coords();
    }
    if (vertex_bytes) memcpy(packet->data, draw->verts, vertex_bytes);
    if (rect_bytes) memcpy(packet->data + vertex_bytes, draw->rects, rect_bytes);
    if (spill) {
        ++rt.overflow;
        rt_call(rt_draw_call, packet);
        free(packet);
    }
    if (hud_start) smbita_hud_probe_note(HUD_RT_QUEUE, hud_start);
}

/* Texture metadata remains stable between synchronous resource operations. */
enum RtResource { RT_CREATE, RT_IMAGE, RT_DESTROY, RT_PREPARED };
typedef struct {
    enum RtResource op;
    void *texture;
    void **target;
    const void *pixels;
    int w, h, u, v, mip;
    unsigned format;
} RtTexture;

static void rt_texture_call(void *argument) {
    RtTexture *a = argument;
    switch (a->op) {
    case RT_CREATE: a->texture = gxm_tex_create(a->pixels, a->w, a->h, a->u, a->v, a->mip); break;
    case RT_IMAGE: gxm_tex_image(a->target, a->pixels, a->w, a->h); break;
    case RT_DESTROY: gxm_tex_destroy(a->texture); break;
    case RT_PREPARED: a->texture = rt_raw_prepared_texture(a->pixels, a->w, a->h, a->format, a->u, a->v, a->mip); break;
    }
}

static void rt_texture_execute(RtTexture *argument) {
    if (rt_enabled) rt_call(rt_texture_call, argument);
    else rt_texture_call(argument);
}

static void rt_zgx_invalidate_call(void *unused);

void smbita_gxm_texture_batch_begin(void) {
    if (rt_on_producer()) rt.texture_batch = 1;
}

void smbita_gxm_texture_batch_end(void) {
    if (!rt.texture_batch || !rt_on_producer()) return;
    rt.texture_batch = 0;
    if (rt.texture_batch_zgx_invalidate) {
        rt.texture_batch_zgx_invalidate = 0;
        RtCall *call = rt_append(RT_CALL, sizeof *call);
        *call = (RtCall){rt_zgx_invalidate_call, NULL};
    }
    if (rt.texture_batch_ops) {
        ++rt.barriers;
        gxm_render_thread_drain();
        atomic_store_explicit(&rt.tex_generation, zgx.tex_gen, memory_order_release);
        if (smbita_load_prof_enabled) {
            char row[100];
            const int n = snprintf(row, sizeof row, "TEXTURE_BATCH queued=%u", rt.texture_batch_ops);
            if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
        }
    }
    rt.texture_upload_bytes = rt.texture_batch_ops = 0;
}

static GxmTexture *rt_queue_texture(const void *pixels, size_t bytes, int w, int h, int u, int v,
                                    int mip, const SmbitaPreparedTexture *prepared) {
    if (!rt.texture_batch || !pixels || !bytes || bytes > 2u * 1024u * 1024u) return NULL;
    GxmTexture *texture = calloc(1, sizeof *texture);
    if (!texture) return NULL;
    texture->rt_async_handle = 1;
    atomic_init(&texture->rt_upload_pending, 1);
    RtTextureUpload *upload = rt_append(RT_TEX_CREATE, offsetof(RtTextureUpload, pixels) + bytes);
    upload->texture = texture;
    upload->w = w; upload->h = h; upload->u = u; upload->v = v; upload->mip = mip;
    upload->host_prepared = prepared != NULL;
    if (prepared) upload->prepared = *prepared;
    memcpy(upload->pixels, pixels, bytes);
    ++rt.texture_batch_ops;
    rt.texture_upload_bytes += bytes;
    if (rt.texture_upload_bytes >= 256u * 1024u) {
        rt_publish();
        rt.texture_upload_bytes = 0;
    }
    return texture;
}

static void *rt_tex_create(const uint32_t *rgba, int w, int h, int u, int v, int mip) {
    if (rt.texture_batch && w > 0 && h > 0 && w <= 4096 && h <= 4096) {
        GxmTexture *texture = rt_queue_texture(rgba, (size_t)w * h * sizeof *rgba,
                                               w, h, u, v, mip, NULL);
        if (texture) return texture;
    }
    RtTexture a = {.op=RT_CREATE,.pixels=rgba,.w=w,.h=h,.u=u,.v=v,.mip=mip};
    rt_texture_execute(&a);
    return a.texture;
}
static void rt_tex_image(void **target, const uint32_t *rgba, int w, int h) {
    RtTexture a = {.op=RT_IMAGE,.target=target,.pixels=rgba,.w=w,.h=h};
    rt_texture_execute(&a);
    if (rt_enabled && target && *target) {
        ((GxmTexture *)*target)->rt_sampler_pending = 0;
        rt_rebind_texture(*target);
    }
}
static void rt_tex_destroy(void *texture) {
    if (!texture) return;
    if (rt_enabled) for (unsigned i = 0; i < 8; ++i)
        if (rt.bound[i] == texture) rt_record_bind(i, NULL);
    if (rt.texture_batch) {
        *(GxmTexture **)rt_append(RT_TEX_DESTROY, sizeof(GxmTexture *)) = texture;
        ++rt.texture_batch_ops;
        return;
    }
    RtTexture a = {.op=RT_DESTROY,.texture=texture};
    rt_texture_execute(&a);
}
static void rt_read_sampler(GxmTexture *texture) {
    if (texture->rt_sampler_pending) return;
    texture->rt_wrap_known = texture->wrap_known;
    texture->rt_wrap_u = texture->wrap_u;
    texture->rt_wrap_v = texture->wrap_v;
    texture->rt_filter_state = texture->filter_state;
}
static void rt_tex_wrap(void *texture, int u, int v) {
    if (!rt_enabled) { gxm_tex_wrap(texture, u, v); return; }
    GxmTexture *t = texture;
    if (!t) return;
    if (t->rt_async_handle && atomic_load_explicit(&t->rt_upload_pending, memory_order_acquire)) {
        t->rt_wrap_known = 0;
    } else {
        rt_read_sampler(t);
        const int wrapped = t->is_swizzled || t->mips > 1;
        SceGxmTextureAddrMode new_u = wrapped ? gxm_wrap(u) : SCE_GXM_TEXTURE_ADDR_CLAMP;
        SceGxmTextureAddrMode new_v = wrapped ? gxm_wrap(v) : SCE_GXM_TEXTURE_ADDR_CLAMP;
        if (t->rt_wrap_known && new_u == t->rt_wrap_u && new_v == t->rt_wrap_v) return;
        t->rt_wrap_known = 1;
        t->rt_wrap_u = new_u;
        t->rt_wrap_v = new_v;
    }
    t->rt_sampler_pending = 1;
    RtSampler *command = rt_append(RT_SAMPLER, sizeof *command);
    *command = (RtSampler){.texture=t,.wrap=1,.u=u,.v=v};
}
static void rt_tex_lod(void *texture, int mip, int min, int mag, float lo, float hi, float bias, int aniso) {
    if (!rt_enabled) { gxm_tex_lod(texture, mip, min, mag, lo, hi, bias, aniso); return; }
    GxmTexture *t = texture;
    if (!t) return;
    if (t->rt_async_handle && atomic_load_explicit(&t->rt_upload_pending, memory_order_acquire)) {
        t->rt_filter_state = 0;
    } else {
        rt_read_sampler(t);
        unsigned state = gxm_filter_state(t, mip, min, mag);
        if (t->rt_filter_state == state) return;
        t->rt_filter_state = state;
    }
    t->rt_sampler_pending = 1;
    RtSampler *command = rt_append(RT_SAMPLER, sizeof *command);
    *command = (RtSampler){.texture=t,.mip=mip,.min=min,.mag=mag,.lo=lo,.hi=hi,.bias=bias,.aniso=aniso};
}

static __attribute__((no_profile_instrument_function)) uint64_t rt_copy_tex(void **handle, int x, int y, int w, int h, int dw, int dh, int format) {
    if (!rt_enabled) return gxm_copy_tex(handle, x, y, w, h, dw, dh, format);
    /* Readback is unavailable. The fallback's ordered commands do not need a drain. */
    return 0; /* Keep the GX core's existing unavailable-readback fallback. */
}
static int rt_copy_tex_result(uint64_t ticket, void *raw, void *conv, int wait) {
    return rt_enabled ? (wait < 0 ? -1 : 0) : gxm_copy_tex_result(ticket, raw, conv, wait);
}
static __attribute__((no_profile_instrument_function)) int rt_read_pixels(int x, int y, int w, int h, int depth, void *out) {
    if (!rt_enabled) return gxm_read_pixels(x, y, w, h, depth, out);
    /* No GPU memory is read on this path. */
    return 0;
}
static __attribute__((no_profile_instrument_function)) int rt_read_pixels_box(int x, int y, int w, int h, int dw, int dh, void *out) {
    if (!rt_enabled) return gxm_read_pixels_box(x, y, w, h, dw, dh, out);
    /* No GPU memory is read on this path. */
    return 0;
}
static void rt_vsync_call(void *on) { gxm_vsync(*(const int *)on); }
static void rt_vsync(int on) {
    if (rt_enabled) rt_call(rt_vsync_call, &on);
    else gxm_vsync(on);
}


void smbita_gxm_background_begin(void) {
    if (!rt_enabled) rt_raw_background_begin();
    else if (rt.background_prefix) rt_append(RT_BACKGROUND_BEGIN, 0);
}
void smbita_gxm_background_end(void) {
    if (!rt_enabled) rt_raw_background_end();
    else if (rt.background_prefix) rt_append(RT_BACKGROUND_END, 0);
}
int smbita_gxm_background_enabled(void) {
    return rt_enabled ? rt.background_prefix != 0 : rt_raw_background_enabled();
}
void smbita_gxm_world_end(void) {
    if (!rt_enabled) { rt_raw_world_end(); return; }
    if (!rt.whole_scene || rt.map_pending) return;
    render_end_frame();
    rt_append(RT_WORLD_END, 0);
    rt.world_ended = 1;
}

int smbita_gxm_minimap_cache_available(void) {
    return rt_enabled && rt.map_period && rt.game_play && !rt.world_ended;
}

int smbita_gxm_minimap_refresh_deferred(void) {
    return rt_enabled && rt.map_deferred;
}

int smbita_gxm_minimap_cache_route(int left, int top, int right, int bottom, int zoom, int steady) {
    if (!steady || !smbita_gxm_minimap_cache_available()) {
        rt.map_valid = rt.map_deferred = 0;
        return 0;
    }
    /* Include the rim which extends outside the terrain's GX scissor. */
    const int margin = 24;
    left = left > margin ? left - margin : 0;
    top = top > margin ? top - margin : 0;
    right = right < 640 - margin ? right + margin : 640;
    bottom = bottom < 480 - margin ? bottom + margin : 480;
    if (right <= left || bottom <= top) return 0;
    const int x = left * FB_W / 640, y = top * FB_H / 480;
    const GxmMapRect rect = {x, y, right * FB_W / 640 - x, bottom * FB_H / 480 - y};
    render_end_frame();
    const int reusable = rt.map_valid && rt.map_stage == rt.stage && rt.map_zoom == zoom &&
                         !memcmp(&rt.map_rect, &rect, sizeof rect);
    extern int smbita_play_frame_extra(void);
    extern int smbita_controls_perf_mode(void) __attribute__((weak));
    const unsigned period = (smbita_controls_perf_mode && smbita_controls_perf_mode() && rt.map_period < 6u)
        ? 6u : rt.map_period;
    const int due = rt.map_age + 1 >= period;
    const int extra = smbita_play_frame_extra();
    if (reusable && (!due || extra)) {
        rt.map_deferred = due;
        rt.map_defers += due;
        ++rt.map_age;
        ++rt.map_reuses;
        smbita_gxm_world_end();
        rt_append(RT_MAP_BLIT, 0);
        return 2;
    }
    rt.map_deferred = 0;
    rt.map_pending = 1;
    rt.map_overlaps += extra;
    ++rt.map_refreshes;
    rt.map_rect = rect;
    rt.map_stage = rt.stage;
    rt.map_zoom = zoom;
    rt.map_age = 0;
    *(GxmMapRect *)rt_append(RT_MAP_BEGIN, sizeof rect) = rect;
    return 1;
}

void smbita_gxm_minimap_cache_finish(void) {
    if (!rt.map_pending) return;
    render_end_frame();
    rt_append(RT_MAP_END, 0);
    rt.map_pending = 0;
    rt.map_valid = rt.world_ended = 1;
}
void smbita_gxm_workload_probe_update(int stage, int theme, const char *main, const char *sub) {
    if (!rt_enabled) { rt_raw_workload_probe_update(stage, theme, main, sub); return; }
    particle_model_count = 0;
    if (rt.stage != stage) rt.map_valid = rt.map_deferred = 0;
    rt.stage = stage;
    rt.game_play = main && sub && !strcmp(main, "MD_GAME") && !strcmp(sub, "SMD_GAME_PLAY_MAIN");
    rt.game_ready = main && sub && !strcmp(main, "MD_GAME") && !strcmp(sub, "SMD_GAME_READY_MAIN");
    rt.author_play = (core0_features & SMBITA_CORE0_STORY_RENDER) && main && sub &&
        !strcmp(main, "MD_AUTHOR") && !strcmp(sub, "SMD_AUTHOR_PLAY_MAIN");
    RtScene *scene = rt_append(RT_SCENE, sizeof *scene);
    scene->stage = stage;
    scene->theme = theme;
    snprintf(scene->main, sizeof scene->main, "%s", main ? main : "");
    snprintf(scene->sub, sizeof scene->sub, "%s", sub ? sub : "");
}
void smbita_gxm_particle_register(const void *model) { rt_raw_particle_register(model); }
int smbita_gxm_particle_registered(const void *model) { return rt_raw_particle_registered(model); }

/* Menu markers only affect subsequent worker draws. The argument lives in
 * the same slot as the ordered call, so there is no stack data to wait for. */
typedef struct { RtCall call; unsigned value; } RtMenuCall;

static void rt_diagnostic_pass_call(void *pass) { rt_raw_diagnostic_menu_pass(*(const unsigned *)pass); }
void smbita_gxm_diagnostic_menu_pass(unsigned pass) {
    if (rt_enabled) {
        RtMenuCall *command = rt_append(RT_CALL, sizeof *command);
        command->value = pass;
        command->call = (RtCall){rt_diagnostic_pass_call, &command->value};
    } else rt_raw_diagnostic_menu_pass(pass);
}
static void rt_diagnostic_dim_call(void *active) { rt_raw_diagnostic_dim_quad(*(const unsigned *)active != 0); }
void smbita_gxm_diagnostic_dim_quad(int active) {
    if (!rt_enabled) { rt_raw_diagnostic_dim_quad(active); return; }
    if (!rt.menu_dim) return;
    render_end_frame();
    RtMenuCall *command = rt_append(RT_CALL, sizeof *command);
    command->value = active != 0;
    command->call = (RtCall){rt_diagnostic_dim_call, &command->value};
}

void *smbita_gxm_alloc_static_vbo(size_t bytes) {
    if (rt_on_producer() && rt.static_full) return NULL;
    return rt_raw_alloc_static_vbo(bytes);
}
unsigned smbita_gxm_static_vbo_generation(void) {
    return rt_enabled ? atomic_load_explicit(&rt.generation, memory_order_acquire) : rt_raw_static_vbo_generation();
}
void smbita_gxm_static_bounds(const void *vertices, const float *source, unsigned count) {
    if (!rt_on_producer()) { rt_raw_static_bounds(vertices, source, count); return; }
    *(StaticBounds *)rt_append(RT_STATIC_BOUNDS, sizeof(StaticBounds)) = static_bounds_make(vertices, source, count);
}
int smbita_gxm_early_visible(const void *vertices, unsigned count, const float mv[16], const float proj[16]) {
    return rt_enabled ? 1 : rt_raw_early_visible(vertices, count, mv, proj);
}
void smbita_gxm_prof_snapshot(SmbitaRegionSnapshot *out) {
    if (rt_on_producer()) memset(out, 0, sizeof *out);
    else rt_raw_prof_snapshot(out);
}
void *smbita_gxm_prepared_texture(const void *raw, unsigned w, unsigned h, unsigned format, int u, int v, int mip) {
    if (rt.texture_batch && diagnostic.mode != DIAG_LINEAR32 && diagnostic.mode != DIAG_SWIZZLED32) {
        const SmbitaPreparedTexture *prepared = smbita_texture_cache_find(raw, w, h, format, mip);
        if (!prepared) return NULL;
        GxmTexture *texture = rt_queue_texture(smbita_texture_cache_data(prepared), prepared->data_bytes,
                                               (int)w, (int)h, u, v, mip, prepared);
        if (texture) return texture;
    }
    RtTexture a = {.op=RT_PREPARED,.pixels=raw,.w=(int)w,.h=(int)h,.u=u,.v=v,.mip=mip,.format=format};
    rt_texture_execute(&a);
    return a.texture;
}

static void rt_dev_stage_call(void *result) { *(int *)result = rt_raw_dev_stage_barrier(); }
int smbita_gxm_dev_stage_barrier(void) {
    if (!rt_enabled) return rt_raw_dev_stage_barrier();
    int result;
    rt_call(rt_dev_stage_call, &result);
    rt.stage_barrier = result == 0;
    return result;
}
static void rt_zgx_invalidate_call(void *unused) { (void)unused; rt_raw_zgx_invalidate(); }
void smbita_gxm_zgx_invalidate(void) {
    if (rt_enabled) {
        if (rt.texture_batch && rt_on_producer()) {
            rt.texture_batch_zgx_invalidate = 1;
            ++rt.texture_batch_ops;
            return;
        }
        rt_call(rt_zgx_invalidate_call, NULL);
    } else rt_raw_zgx_invalidate();
}

/* The experimental asset routes are outside the threaded pipeline. Their
 * callers keep using the normal GX submissions when scene quality is zero. */
int smbita_gxm_set_native_packets(int stage) { return rt_enabled ? 0 : rt_raw_set_native_packets(stage); }
int smbita_gxm_retained_shape(const void *shape, const void *obj, const float ambient[3],
                              unsigned lights, int attn, unsigned mode, int fog_off) {
    return rt_enabled ? 0 : rt_raw_retained_shape(shape, obj, ambient, lights, attn, mode, fog_off);
}
void *smbita_gxm_stage_atlas_create(const void *pixels, unsigned w, unsigned h, unsigned levels) {
    return rt_enabled ? NULL : rt_raw_stage_atlas_create(pixels, w, h, levels);
}
void smbita_gxm_stage_atlas_destroy(void *texture) {
    if (!rt_enabled) rt_raw_stage_atlas_destroy(texture);
}
int smbita_gxm_draw_material_batch(GxDrawCall *draw, void *const *handles,
                                  unsigned count, int cull) {
    return rt_enabled ? 0 : rt_raw_draw_material_batch(draw, handles, count, cull);
}
int smbita_gxm_draw_stage_atlas(GxDrawCall *draw, GxDrawConsts *constants, void *texture, int cull, int addressing) {
    return rt_enabled ? 0 : rt_raw_draw_stage_atlas(draw, constants, texture, cull, addressing);
}
void smbita_gxm_draw_minimap_terrain(const GxDrawCall *draw) {
    if (!rt_enabled) rt_raw_draw_minimap_terrain(draw);
    else rt_draw(draw);
}

const GxGpu gx_gpu_gl = {
    .name = "Vita native sceGxm",
    .init = rt_init, .shutdown = rt_shutdown, .begin_frame = rt_begin,
    .resize = gxm_resize, .present = rt_present, .set_vsync = rt_vsync,
    .set_viewport = rt_viewport, .set_scissor = rt_scissor, .set_blend = rt_blend,
    .set_depth = rt_depth, .set_cull = rt_cull, .clear = rt_clear,
    .tex_create = rt_tex_create, .tex_image = rt_tex_image, .tex_wrap = rt_tex_wrap,
    .tex_lod = rt_tex_lod, .tex_destroy = rt_tex_destroy, .bind_tex = rt_bind, .draw = rt_draw,
    .read_pixels = rt_read_pixels, .read_pixels_box = rt_read_pixels_box,
    .copy_tex = rt_copy_tex, .copy_tex_result = rt_copy_tex_result,
    .read_frame = gxm_read_frame, .capture = gxm_capture, .restore = gxm_restore
};

__attribute__((no_profile_instrument_function))
unsigned smbita_gxm_queued_vertex_bytes(void) { return rt.vertex_bytes; }
