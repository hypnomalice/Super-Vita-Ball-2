/* GMA material and matrix owners stay live. Converted triangles are resident
 * for one static VBO generation and may be used by a base draw or a receiver. */
extern int fn_1_D5A2C(void) __attribute__((weak));
extern int smbita_native_minimap_enabled __attribute__((weak));
extern int smbita_gx_draw_stage_atlas(const float *, unsigned, void *, int, int, int) __attribute__((weak));
#include "gx_scene_quality.h"
extern int smbita_gx_draw_material_batch(const float *, unsigned, GXTexObj *const *, unsigned, int) __attribute__((weak));
extern unsigned smbita_deferred_scope;
unsigned smbita_far_scenery;
unsigned smbita_material_batch_stats[3];
static int smbita_same_shape_material(const struct GMAShape *, const struct GMAShape *);

static int world_allow_minimap(void) {
    return !s_scene_minimap || (&smbita_native_minimap_enabled && smbita_native_minimap_enabled);
}

static int world_upload(WorldGeometry *pack) {
    if (!smbita_gxm_static_vbo_generation || !smbita_gxm_alloc_static_vbo) return 0;
    unsigned generation=smbita_gxm_static_vbo_generation();
    if (pack->white && pack->generation==generation) return 1;
    pack->white=smbita_gxm_alloc_static_vbo(pack->vertex_count*64u);
    if (!pack->white) return 0;
    memcpy(pack->white,pack->cpu,pack->vertex_count*64u);
    if (smbita_gxm_static_bounds)
        for (unsigned i=0;i<pack->shape_count;++i) {
            const WorldShape *s=pack->shapes+i;
            if (s->count) smbita_gxm_static_bounds(pack->white+s->first*16u,
                pack->cpu+s->first*16u,s->count);
        }
    pack->generation=generation;
    return 1;
}

static int world_ccw_mode(const WorldShape *s) {
    return s->two_sided ? CULL_NONE : static_cull(0);
}
static void world_restore_cull(const WorldShape *s) {
    GXSetCullMode_cached(s->two_sided ? CULL_NONE : static_cull(!!(s->bits&2)));
}

/* Compile ordered triangles for complete, opaque, one-layer materials. The
 * shared GX shader still owns lights, fog and the texture combiner. */
static unsigned world_draw_material_batch(struct GMAModel *model, SmbitaShapePacket *packet,
                                          unsigned remaining) {
    unsigned scope = smbita_deferred_scope ? SMBITA_BATCH_DEFERRED :
        packet->backdrop_row ? SMBITA_SIMPLIFY_SCENERY : SMBITA_BATCH_STAGE;
    if (!(smbita_scene_quality_mask() & scope) || remaining < 2 || !packet->world_row ||
        (packet->backdrop_row && !smbita_far_scenery && scope != SMBITA_BATCH_DEFERRED) ||
        s_scene_minimap || g_smbita_actor_reference || s_custom_tex_mtx_on ||
        s_materialAlpha != 1.0f || !smbita_gx_draw_material_batch ||
        !smbita_gxm_alloc_static_vbo || !smbita_gxm_static_vbo_generation) return 0;
    for (unsigned i = 0; i < 4; ++i)
        if (s_postMult[i] != 1.0f || s_postAdd[i] != 0.0f) return 0;

    WorldGeometry *pack = packet->backdrop_row ? &backdrop_geometry : &stage_geometry;
    const WorldShape *first = pack->shapes + packet->world_row - 1;
    const struct GMAShape *shape = packet->shape;
    const struct GMATevLayer *layers = (const void *)((const u8 *)model + 0x40);
    GXTexObj *objects[7];
    const WorldShape *sources[7];
    unsigned vertices = 0, count = 0;
    const unsigned material_flags = 1u | 4u | 8u | SHAPE_FLAG_VERT_COLORS;
    while (count < remaining && count < 7) {
        const SmbitaShapePacket *part = packet + count;
        const struct GMAShape *candidate = part->shape;
        if (part->backdrop_row != packet->backdrop_row || !part->world_row ||
            candidate->tevLayerCount != 1 || candidate->alpha != 255 ||
            (candidate->flags & (SHAPE_FLAG_SIMPLE_MATERIAL | SHAPE_FLAG_VERT_COLORS |
                                  SHAPE_FLAG_CUSTOM_BLEND_SRC | SHAPE_FLAG_CUSTOM_BLEND_DST)) ||
            ((candidate->flags ^ shape->flags) & material_flags) ||
            ((shape->flags & 8u) &&
             (memcmp(&candidate->materialColor, &shape->materialColor, sizeof shape->materialColor) ||
              memcmp(&candidate->ambientColor, &shape->ambientColor, sizeof shape->ambientColor))) ||
            ((shape->flags & 1u) && memcmp(&candidate->materialColor, &shape->materialColor,
                                           sizeof shape->materialColor))) break;
        const WorldShape *range = pack->shapes + part->world_row - 1;
        if (range->attrs != 0x2600u || range->two_sided != first->two_sided ||
            !range->count || range->count > 65535u - vertices) break;
        unsigned id = candidate->tevLayerIdxs[0];
        if (id >= model->tevLayerCount) break;
        const struct GMATevLayer *layer = layers + id;
        if (!layer->texObj || (layer->flags & (0x20000u | TEV_LAYER_ALPHA_BLEND |
              TEV_LAYER_TYPE3 | TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR |
              TEV_LAYER_WORLD_SPECULAR2)) || layer->blendMode[3] != 0) break;
        objects[count] = layer->texObj;
        sources[count++] = range;
        vertices += range->count;
    }
    if (count < 2) return 0;

    unsigned generation = smbita_gxm_static_vbo_generation();
    if (!packet->material_vertices || packet->material_generation != generation ||
        packet->material_revision != world_geometry_revision || packet->material_shapes != count) {
        float *copy = malloc((size_t)vertices * 64u);
        if (!copy) return 0;
        float *dst = copy;
        for (unsigned i = 0; i < count; ++i) {
            const WorldShape *range = sources[i];
            memcpy(dst, pack->cpu + range->first * 16u, (size_t)range->count * 64u);
            for (unsigned v = 0; v < range->count; ++v, dst += 16)
                dst[12] = (float)(i + 1);
        }
        float *gpu = smbita_gxm_alloc_static_vbo((size_t)vertices * 64u);
        if (gpu) memcpy(gpu, copy, (size_t)vertices * 64u);
        free(copy);
        if (!gpu) return 0;
        packet->material_vertices = gpu;
        packet->material_generation = generation;
        packet->material_revision = world_geometry_revision;
        packet->material_shapes = count;
    }
    struct DrawColor color;
    bind_shape_material(model, (struct GMAShape *)shape, &color);
    if (!smbita_gx_draw_material_batch(packet->material_vertices, vertices, objects, count,
                                      world_ccw_mode(first))) return 0;
    GXLoadTexObj_cached(objects[count - 1], 1);
    world_restore_cull(sources[count - 1]);
    smbita_material_batch_stats[scope == SMBITA_BATCH_STAGE ? 0 :
                               scope == SMBITA_SIMPLIFY_SCENERY ? 1 : 2] += count - 1;
    return count;
}

static int world_draw_atlas(const SmbitaModelPacket *model) {
    if (!world_atlas || !model || !model->world_model_row || s_scene_minimap ||
        s_custom_material_cb || s_custom_tex_mtx_on || s_avdisp_flag_320 || g_mtx_trace ||
        s_materialAlpha != 1.0f || smbita_scene_zero_gx_enabled() ||
        !smbita_gxm_stage_atlas_create || !smbita_gx_draw_stage_atlas ||
        !smbita_gxm_alloc_static_vbo || !smbita_gxm_static_vbo_generation) return 0;
    for (unsigned i = 0; i < 4; ++i)
        if (s_postMult[i] != 1.0f || s_postAdd[i] != 0.0f) return 0;

    const WorldAtlasSpan *span = world_atlas + model->world_model_row - 1;
    if (!span->count) return 0;
    const SmbitaShapePacket *first = s_scene_shapes + model->first;
    int fog_off = !!(first->shape->flags & 4u);
    for (unsigned i = 0; i < model->opaque; ++i) {
        const struct GMAShape *shape = first[i].shape;
        if (!first[i].world_row || shape->alpha != 255 || shape->tevLayerCount != 1 ||
            (shape->flags & 0x1e0u) || !!(shape->flags & 4u) != fog_off) return 0;
    }

    const size_t bytes = (size_t)atlas_vertex_count * 64u;
    if (!atlas_texture) {
        const void *pixels = (const unsigned char *)atlas_vertices + bytes;
        atlas_texture = smbita_gxm_stage_atlas_create(pixels, atlas_width, atlas_height, atlas_mip_levels);
        if (!atlas_texture) return 0;
    }
    unsigned generation = smbita_gxm_static_vbo_generation();
    if (!atlas_gpu || generation != atlas_generation) {
        atlas_gpu = smbita_gxm_alloc_static_vbo(bytes);
        if (!atlas_gpu) return 0;
        memcpy(atlas_gpu, atlas_vertices, bytes);
        atlas_generation = generation;
    }
    int cull = span->double_sided ? CULL_NONE : static_cull(0);
    int ok = smbita_gx_draw_stage_atlas(atlas_gpu + span->first * 16u, span->count,
                                         atlas_texture, cull, fog_off, atlas_addressing);
    if (ok) g_smbita_join_saved += model->opaque - 1;
    return ok;
}

#include "gx_backdrop_draw.inc"

static int world_draw_range(const SmbitaShapePacket *p, const struct DrawColor *col,
                            int textured, unsigned count, const WorldShape *last) {
    if (col->useVtxColor) return 0;
    WorldGeometry *pack=p->backdrop_row ? &backdrop_geometry : &stage_geometry;
    const WorldShape *s=pack->shapes+p->world_row-1;
    int tc=!!(s->attrs&0x2000);
    if ((tc && !textured) || !world_upload(pack)) return 0;
    u8 rgba[4]={col->r,col->g,col->b,col->a};
    if (!s_post_in_tev)
        for (int i=0;i<4;++i) rgba[i]=post_color_u8(rgba[i],i);
    unsigned key; memcpy(&key,rgba,4);
    const float *vertices=pack->white+s->first*16u;
    if (key!=~0u) {
        /* The cache key of a tinted VBO is one shape, not a variable span. */
        if (count != s->count) return 0;
        WorldColour *c=pack->colour+p->world_row-1;
        if (c->colour_vbo && c->generation==pack->generation) {
            if (c->colour!=key) return 0;
        } else {
            float *scratch=malloc(s->count*64u);
            if (!scratch) return 0;
            float *tinted=smbita_gxm_alloc_static_vbo(s->count*64u);
            if (!tinted) { free(scratch); return 0; }
            float tint[4];
            for (int j=0;j<4;++j) tint[j]=rgba[j]*(1.0f/255.0f);
            const float *src=pack->cpu+s->first*16u;
            for (unsigned i=0;i<s->count;++i,src+=16) {
                float v[16]; memcpy(v,src,64); memcpy(v+6,tint,16);
                memcpy(scratch+i*16u,v,64);
            }
            memcpy(tinted,scratch,s->count*64u);
            if (smbita_gxm_static_bounds) smbita_gxm_static_bounds(tinted,scratch,s->count);
            free(scratch);
            c->colour=key; c->generation=pack->generation; c->colour_vbo=tinted;
        }
        vertices=c->colour_vbo;
    }
    GXSetCullMode_cached(world_ccw_mode(s));
    int ok=smbita_gx_dl_replay(0x90,tc,vertices,(int)count);
    world_restore_cull(last);
    smbita_world_stats[0]+=ok;
    return ok;
}

static int world_draw_shape(const SmbitaShapePacket *p, const struct DrawColor *col, int textured) {
    if (!p || !p->world_row || !world_allow_minimap() || s_custom_material_cb || s_avdisp_flag_320 ||
        g_mtx_trace || smbita_scene_zero_gx_enabled()) return 0;
    const WorldShape *shape = (p->backdrop_row ? backdrop_geometry.shapes : world_shape) + p->world_row - 1;
    return world_draw_range(p, col, textured, shape->count, shape);
}

/* Adjacent identical materials can use one native draw with the model's
 * current transform. Preserve order and test live material bytes before
 * grouping. Only constant-white runs use the shared vertex buffer. */
static int world_same_material(const struct GMAModel *model,const struct GMAShape *a,const struct GMAShape *b) {
    if (smbita_same_shape_material(a,b)) return 1;
    if (!world_scene_enabled() || memcmp(a,b,0x16) || a->blendFactors!=b->blendFactors ||
        a->vtxAttrs!=b->vtxAttrs || a->tevLayerCount>3) return 0;
    const struct GMATevLayer *layers=(const struct GMATevLayer *)((const u8 *)model+0x40);
    for (unsigned i=0;i<a->tevLayerCount;++i) {
        unsigned ai=a->tevLayerIdxs[i],bi=b->tevLayerIdxs[i];
        if (ai>=model->tevLayerCount || bi>=model->tevLayerCount) return 0;
        if (ai==bi) continue;
        const struct GMATevLayer *x=layers+ai,*y=layers+bi;
        if (memcmp(x,y,8) || x->blendMode[3]!=y->blendMode[3] ||
            ((x->flags & 0x100000u) && x->fillerC[0]!=y->fillerC[0]) ||
            x->imageData!=y->imageData || !x->texObj || !y->texObj ||
            memcmp(x->texObj,y->texObj,sizeof *x->texObj)) return 0;
    }
    return 1;
}

static unsigned world_join_shapes(struct GMAModel *model, const SmbitaShapePacket *p,
                                  unsigned remaining, int parent_inside) {
    if (remaining < 2 || !p->world_row || !world_allow_minimap() || smbita_scene_zero_gx_enabled()) return 0;
    const WorldShape *first = (p->backdrop_row ? backdrop_geometry.shapes : world_shape) + p->world_row - 1;
    const WorldShape *last = first;
    unsigned count = first->count;
    unsigned n = 1;
    while (n < remaining && p[n].backdrop_row==p->backdrop_row && p[n].world_row == p->world_row + n) {
        const WorldShape *next = first + n;
        if (next->attrs != first->attrs || next->two_sided != first->two_sided ||
            next->first != first->first + count || next->count > 65535u - count ||
            !world_same_material(model,p->shape, p[n].shape)) break;
        count += next->count;
        last = next;
        ++n;
    }
    if (n == 1) return 0;
    if (!parent_inside && smbita_gx_scene_visible) {
        unsigned visible = 0;
        for (unsigned i = 0; i < n && !visible; ++i)
            visible = smbita_gx_scene_visible(&p[i].bounds);
        if (!visible) return n;
    }
    struct DrawColor col;
    int textured = bind_shape_material(model, (struct GMAShape *)p->shape, &col);
    if (!world_draw_range(p, &col, textured, count, last)) return 0;
    g_smbita_join_saved += n - 1;
    return n;
}

static int world_draw_receiver(struct GMAModel *model) {
    if (!world_stage || current_stage_id!=(int)world_stage || !fn_1_D5A2C ||
        s_custom_material_cb!=(void *)fn_1_D5A2C || !gx_tex_gxfx_active() ||
        s_avdisp_flag_320 || g_mtx_trace || !model->opaqueShapeCount) return 0;
    for (int i=0;i<4;++i) if (post_color_u8(255.0f,i)!=255) return 0;
    SmbitaModelPacket *p=smbita_scene_model_packet(model);
    if (!p) return 0;
    const SmbitaShapePacket *packet=s_scene_shapes+p->first;
    if (!packet->world_row || packet->backdrop_row) return 0;
    const WorldShape *first=world_shape+packet->world_row-1, *last=first;
    unsigned count=0;
    for (unsigned i=0;i<p->opaque;++i) {
        if (packet[i].world_row!=packet->world_row+i) return 0;
        last=first+i;
        if (last->two_sided!=first->two_sided || last->attrs!=first->attrs ||
            last->first!=first->first+count) return 0;
        count+=last->count;
    }
    if (count>65535 || !world_upload(&stage_geometry)) return 0;
    struct DrawColor col;
    bind_shape_material(model,(struct GMAShape *)packet->shape,&col);
    GXSetCullMode_cached(world_ccw_mode(first));
    int ok=smbita_gx_dl_replay(0x90,!!(first->attrs&0x2000),world_white+16u*first->first,count);
    world_restore_cull(last);
    if (ok) { ++smbita_world_stats[1]; smbita_world_stats[2]+=p->opaque; }
    return ok;
}
