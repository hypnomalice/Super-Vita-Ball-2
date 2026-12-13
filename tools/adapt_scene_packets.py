"""Prepare immutable geometry and reject invisible models before materials."""
from adapt_gx_state_guards import function_span

TOPO_EMIT=r'''
/* Decoded topology lives in cached RAM. Read animation positions, normals,
 * UVs and colours anew; write into the measured CPU staging buffer only. */
static void smbita_deform_write_vertices(float *bulk, const SmbitaTopology *t, const u8 *base,
                                         const struct DrawColor *col, int emitTex, int compressed) {
#ifdef __vita__
    if (smbita_core0_audit && &smbita_lava_wave_active && smbita_lava_wave_active)
        smbita_lava_audit_decode(LAVA_VERT_PREPARED, t->count);
    if (smbita_actor_render_scope) smbita_actor_job_note(0, t->count, 0, 0);
#endif
    const u8 material[4]={col->r,col->g,col->b,col->a};float fixed[16];
    if(!col->useVtxColor)smbita_deform_color(fixed,material);
    const uint32_t *offsets=s_scene_offsets+t->first;
    for(unsigned i=0;i<t->count;++i,bulk+=16) {
        const u8 *vp=base+offsets[i];
        if(compressed) {
            for(unsigned j=0;j<3;++j) {bulk[j]=rd_s16(vp+j*2)*POS_S16_SCALE;bulk[j+3]=rd_s16(vp+6+j*2)*NRM_S16_SCALE;}
            bulk[10]=emitTex?rd_s16(vp+12)*TEX_S16_SCALE:-1.0f;
            bulk[11]=emitTex?rd_s16(vp+14)*TEX_S16_SCALE:-1.0f;
        } else {
            smbita_deform_f32(bulk, (const float *)vp, col, fixed, emitTex);
            continue;
        }
        if(col->useVtxColor)smbita_deform_color(bulk,vp+(compressed?24:48));
        else memcpy(bulk+6,fixed+6,16);
        bulk[12]=bulk[13]=bulk[14]=bulk[15]=0;
    }
}

static int smbita_deform_prepared(const void *indices,u32 entries,const u8 *base,
                                  const struct DrawColor *col,int emitTex,int compressed) {
    const SmbitaTopology *t=smbita_scene_topology(indices,entries,compressed);
    if(!t)return 0;
    GXBegin(compressed?0x99:0x98,compressed?1:0,(u16)t->count);
    int duplicate=0;float *bulk=smbita_gx_dl_alloc((int)t->count,emitTex,&duplicate);
    if(!bulk)return 0;
    smbita_deform_write_vertices(bulk, t, base, col, emitTex, compressed);
    if(duplicate)memcpy(bulk-16,bulk,64);
    GXEnd();++g_smbita_scene_stats[SCENE_TOPO_EMIT];return 1;
}
'''

def adapt_avdisp(source):
    declaration='struct GMAModel;\nvoid smbita_scene_cache_invalidate(void);\nvoid smbita_scene_model_register(const struct GMAModel *);\nvoid render_end_frame(void);\n'
    source='#include "vita_render_jobs.h"\n#include "vita_load_prof.h"\n'+declaration+source
    specular_hook = 'static void tev_stage_simple('
    source = source.replace(specular_hook, r'''
static void smbita_prepare_replay_specular(unsigned specular) {
    load_texmtx0();
    if ((specular & 1u) && !s_ptTexMtx0Loaded) {
        compute_pttexmtx0();
        s_ptTexMtx0Loaded = 1;
    }
}

''' + specular_hook, 1)
    for name in ('g_init_gma_model_materials','fn_800694F4'):
        # g_init returns a pointer; the generic void-only helper cannot parse it.
        at=source.index(name+'(');brace=source.index('{',at)
        source=source[:brace+1]+'\n    smbita_scene_cache_invalidate();'+source[brace+1:]
    marker='    return ret;'
    a=source.index('GXTexObj *g_init_gma_model_materials(');b=source.index('/* ----',a)
    body=source[a:b];assert body.count(marker)==1
    body=body.replace(marker,'    smbita_scene_model_register(model);\n'+marker,1)
    source=source[:a]+body+source[b:]
    marker='struct DrawColor\n{'
    assert source.count(marker)==1
    source=source.replace(marker,'#include "gx_scene_packets.h"\n'+marker,1)
    marker='static void emit_indexed_f32('
    at=source.index(marker);source=source[:at]+TOPO_EMIT+'\n'+source[at:]
    for name,indices,compressed in [('emit_indexed_f32','w',0),('emit_indexed_s16','stream',1)]:
        a,brace,b=function_span(source,name);body=source[a:b]
        marker='    while (w < end) {' if not compressed else '    while (p < end) {'
        assert body.count(marker)==1
        body=body.replace(marker,f'    if(smbita_deform_prepared({indices},entries,vtxBase,col,emitTex,{compressed}))return;\n'+marker,1)
        source=source[:a]+body+source[b:]
    marker='static struct GMAShape *draw_shape(struct GMAModel *model,\n                                   struct GMAShape *shape)\n{'
    assert source.count(marker)==1
    source=source.replace(marker, r'''
#include "gx_shadow_bounds.h"
static const void *s_shadow_model;
static const SmbitaShadowBounds *s_shadow_bounds;
static unsigned s_shadow_count;

/* This callback appends one projected shadow stage using TEXMTX5. The
 * first material computes the projection and must always execute normally.
 * Only subsequent materials can reuse it, without any concurrent scroll. */
extern void fn_1_8CCF8(struct BallEnvArg *) __attribute__((weak));
extern void fn_1_8010C(struct BallEnvArg *) __attribute__((weak));
extern const float *smbita_gx_projection5(void) __attribute__((weak));
static int smbita_projected_material(void) {
    return s_avdisp_flag_320 && s_avdisp_flag_320 == (uintptr_t)fn_1_8CCF8 &&
           !s_custom_tex_mtx_on && smbita_gx_projection5 &&
           smbita_gxm_rt_variants_enabled && smbita_gxm_rt_variants_enabled();
}

int smbita_shadow_model_overlap(struct GMAModel *model, const SmbitaShadowBounds *bounds) {
    const SmbitaModelPacket *packet = smbita_scene_model_packet(model);
    return !packet || smbita_shadow_bounds_overlap(&packet->bounds, bounds);
}

void smbita_shadow_set_scope(const void *model, const SmbitaShadowBounds *bounds, unsigned count) {
    s_shadow_model = model;
    s_shadow_bounds = bounds;
    s_shadow_count = count;
}

''' + marker, 1)
    source=source.replace(marker,marker.replace('struct GMAShape *shape)','struct GMAShape *shape, const SmbitaShapePacket *packet)')+r'''
    if (s_shadow_model == model && packet && packet->shape == shape) {
        unsigned i = 0;
        while (i < s_shadow_count && !smbita_shadow_bounds_overlap(&packet->bounds, &s_shadow_bounds[i])) ++i;
        if (i == s_shadow_count) return packet->next;
    }
    if(!parent_inside && packet && packet->shape==shape && smbita_gx_scene_visible &&
       !smbita_gx_scene_visible(&packet->bounds)) {
        ++g_smbita_scene_stats[s_scene_minimap?SCENE_MAP_SHAPE_CULL:SCENE_SHAPE_CULL];
        return packet->next;
    }
    int zgx_captured = 0;
#ifdef __vita__
    extern int smbita_platform_main_view, smbita_retained_background_view;
    if (opaque && packet && packet->shape == shape && !s_scene_minimap &&
        (smbita_platform_main_view || smbita_retained_background_view || smbita_deferred_scope) &&
        (smbita_scene_quality_mask() & SMBITA_RETAINED_WORLD) &&
        smbita_gxm_retained_shape && !s_custom_material_cb && !s_avdisp_flag_320 &&
        !s_custom_tex_mtx_on && !g_mtx_trace && s_materialAlpha == 1.0f &&
        !model->translucentShapeCount && shape->alpha == 255 && shape->tevLayerCount == 1 &&
        !(shape->flags & (SHAPE_FLAG_VERT_COLORS | SHAPE_FLAG_CUSTOM_BLEND_SRC |
                          SHAPE_FLAG_CUSTOM_BLEND_DST | SHAPE_FLAG_SIMPLE_MATERIAL)) &&
        s_postMult[0] == 1 && s_postMult[1] == 1 && s_postMult[2] == 1 && s_postMult[3] == 1 &&
        s_postAdd[0] == 0 && s_postAdd[1] == 0 && s_postAdd[2] == 0 && s_postAdd[3] == 0 &&
        shape->tevLayerIdxs[0] < model->tevLayerCount) {
        const struct GMATevLayer *layers = (const void *)((const u8 *)model + 0x40);
        const struct GMATevLayer *layer = layers + shape->tevLayerIdxs[0];
        if (layer->texObj && !(layer->flags & 0x12a003u) && layer->blendMode[3] == 0) {
            int status = smbita_gxm_retained_shape(shape, layer->texObj, s_ambient, s_lightMask,
                s_lightAttnFn, s_avdisp_mode_374, !!(shape->flags & 4u));
            if (status > 0) return packet->next;
            zgx_captured = status < 0;
        }
    }
#endif
    if (smbita_core0_audit) {
        unsigned blockers = 0;
        if (!packet || packet->shape != shape) blockers |= ZGX_NO_PACKET;
        if (!opaque) blockers |= ZGX_TRANSLUCENT;
        if (s_materialAlpha != 1.0f) blockers |= ZGX_ALPHA;
        for (unsigned c = 0; c < 4; ++c) {
            if (s_postMult[c] != 1.0f) blockers |= ZGX_POST_MULT;
            if (s_postAdd[c] != 0.0f) blockers |= ZGX_POST_ADD;
        }
        if (s_custom_material_cb) blockers |= ZGX_CALLBACK;
        if (s_avdisp_flag_320) blockers |= ZGX_FLAG_320;
        if (model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE)) blockers |= ZGX_MODEL_FLAGS;
        if (s_scene_minimap || g_mtx_trace) blockers |= ZGX_OTHER;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            const struct GMATevLayer *layers = (const void *)((const u8 *)model + 0x40);
            for (unsigned i = 0; i < shape->tevLayerCount && i < 3; ++i) {
                unsigned idx = shape->tevLayerIdxs[i];
                if (idx >= model->tevLayerCount) blockers |= ZGX_BAD_LAYER;
                else if (layers[idx].flags & (TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR |
                                              TEV_LAYER_WORLD_SPECULAR2)) blockers |= ZGX_SPECULAR;
            }
        }
        smbita_core0_audit_shape(blockers);
    }
    const int variants = smbita_gxm_rt_variants_enabled && smbita_gxm_rt_variants_enabled();
    const int threaded_zgx = smbita_gxm_rt_shapes_enabled && smbita_gxm_rt_shapes_enabled() &&
        smbita_gxm_rt_shape && (opaque || variants) && !s_scene_minimap && !g_mtx_trace;
    const int neutral_material = s_materialAlpha == 1.0f &&
        s_postMult[0] == 1.0f && s_postMult[1] == 1.0f && s_postMult[2] == 1.0f && s_postMult[3] == 1.0f &&
        s_postAdd[0] == 0.0f && s_postAdd[1] == 0.0f && s_postAdd[2] == 0.0f && s_postAdd[3] == 0.0f;
    const int material_eligible = neutral_material || (threaded_zgx && variants &&
        (s_materialAlpha == 1.0f || (!(shape->flags & 1u) &&
           s_materialAlpha >= 0.0f && s_materialAlpha <= 1.0f)));
    if ((smbita_scene_zero_gx_enabled() || threaded_zgx) && packet && packet->shape == shape &&
        !s_custom_material_cb && (!s_avdisp_flag_320 ||
            (threaded_zgx && !s_material_first && smbita_projected_material())) && material_eligible &&
        !(model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE)) &&
        &smbita_gxm_zgx_replay && &smbita_gxm_zgx_capture_begin) {
        int zgx_ok = 1;
        unsigned specular = 0;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            const struct GMATevLayer *tl = (const struct GMATevLayer *)((u8 *)model + 0x40);
            for (unsigned li = 0; li < shape->tevLayerCount && li < 3; ++li) {
                if (shape->tevLayerIdxs[li] >= model->tevLayerCount) {
                    zgx_ok = 0;
                    break;
                }
                const unsigned layer = tl[shape->tevLayerIdxs[li]].flags;
                if (layer & (TEV_LAYER_ALPHA_BLEND | TEV_LAYER_TYPE3)) continue;
                if (layer & TEV_LAYER_VIEW_SPECULAR) specular |= 1u;
                else if (layer & (TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2)) specular |= 2u;
            }
        }
        /* The first world-specular draw must install the model's ramp and
         * post matrices in GX. Later shapes can replay their captured TEV. */
        if (specular && (!threaded_zgx || !variants || !smbita_core0_feature(1u) ||
            ((specular & 2u) && !s_ptTexMtx12Loaded)))
            zgx_ok = 0;
        const float *custom_tm = s_avdisp_flag_320 ? smbita_gx_projection5() :
                                 s_custom_tex_mtx_on ? &s_custom_tex_mtx[0][0] : NULL;
        if (zgx_ok && (!s_avdisp_flag_320 || custom_tm)) {
            render_end_frame();
            int fog_off = (shape->flags & (1u << 2)) != 0;
            if (threaded_zgx) {
                const int result = smbita_gxm_rt_shape(shape, s_ambient, s_lightMask, s_lightAttnFn,
                    s_avdisp_mode_374, fog_off, custom_tm, s_materialAlpha,
                    neutral_material ? NULL : s_postMult, neutral_material ? NULL : s_postAdd,
                    specular, (specular & 2u) ? s_infLightColor : NULL, smbita_prepare_replay_specular,
                    s_avdisp_flag_320 ? 45u : custom_tm ? 36u : 0u);
                smbita_core0_audit_lookup(result);
                if (result > 0) return packet->next;
                zgx_captured = result < 0;
            } else if (smbita_gxm_zgx_replay(shape, s_ambient, s_lightMask, s_lightAttnFn,
                                               s_avdisp_mode_374, fog_off, custom_tm, s_materialAlpha)) {
                return packet->next;
            } else if (!s_custom_tex_mtx_on) {
                smbita_gxm_zgx_capture_begin(shape, s_ambient, s_lightMask, s_lightAttnFn, s_avdisp_mode_374, fog_off, s_materialAlpha);
                zgx_captured = 1;
            }
        }
    }
''',1)
    a=source.index('static struct GMAShape *draw_shape(')
    b=source.index('/* ---- deformable',a)
    body=source[a:b]
    before='    /* display list 0 shows front faces'
    assert body.count(before)==1
    body=body.replace(before,'''    const void *previous_packet = g_smbita_native_shape;
    g_smbita_native_shape = packet && packet->shape==shape ? shape : NULL;
'''+before,1)
    end='    return (struct GMAShape *)dl;'
    assert body.count(end)==1
    body=body.replace(end,'    if (zgx_captured && &smbita_gxm_zgx_capture_end) smbita_gxm_zgx_capture_end();\n    g_smbita_native_shape = previous_packet;\n'+end,1)
    body=body.replace('const SmbitaShapePacket *packet)', 'const SmbitaShapePacket *packet, int opaque, int parent_inside)')
    body=body.replace('    const void *previous_packet =', '''#ifdef __vita__
    if (opaque && world_draw_shape(packet,&col,textured)) {
        if (zgx_captured && smbita_gxm_zgx_capture_end) smbita_gxm_zgx_capture_end();
        return packet->next;
    }
#endif
    if (!zgx_captured && opaque && !g_mtx_trace && !g_smbita_native_shape &&
        smbita_draw_face_pair(model, shape, &col, textured))
        return (struct GMAShape *)(dl + shape->dispListSizes[0] + shape->dispListSizes[1]);
    const void *previous_packet =''')
    source=source[:a]+'const void *g_smbita_native_shape;\nextern long g_mtx_trace;\n#include "gx_face_join.inc"\n#ifdef __vita__\n#include "gx_world_draw.inc"\n#include "gx_town_visibility.inc"\n#endif\n'+body+'\n#include "gx_shape_join.inc"\n'+source[b:]
    a=source.index('static const u8 *draw_deformable_shape(')
    b=source.index('static void draw_deformable_model(',a)
    dbody=source[a:b]
    dmark='    struct DrawColor col;\n    int textured = bind_shape_material(model, shape, &col);'
    assert dbody.count(dmark)==1
    dbody=dbody.replace(dmark,r'''    int zgx_def_cap = 0;
    if (smbita_gxm_rt_models_enabled && smbita_gxm_rt_models_enabled() &&
        smbita_gxm_rt_deform && smbita_gxm_rt_deform_reserve && s_scene_deform_owner == model &&
        !s_scene_minimap && !s_custom_material_cb && !s_avdisp_flag_320 && !s_custom_tex_mtx_on &&
        s_materialAlpha == 1.0f && !(shape->dispListFlags & ~3u) &&
        !(shape->flags & (SHAPE_FLAG_CUSTOM_BLEND_SRC | SHAPE_FLAG_CUSTOM_BLEND_DST)) &&
        s_postMult[0] == 1.0f && s_postMult[1] == 1.0f && s_postMult[2] == 1.0f && s_postMult[3] == 1.0f &&
        s_postAdd[0] == 0.0f && s_postAdd[1] == 0.0f && s_postAdd[2] == 0.0f && s_postAdd[3] == 0.0f) {
        const struct GMATevLayer *layers = (const void *)((const u8 *)model + 0x40);
        int eligible = 1;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            if (shape->tevLayerCount > 3) eligible = 0;
            for (unsigned i = 0; eligible && i < shape->tevLayerCount; ++i) {
                const unsigned idx = shape->tevLayerIdxs[i];
                if (idx >= model->tevLayerCount || (layers[idx].flags &
                    (TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2)))
                    eligible = 0;
            }
        }
        const SmbitaTopology *topo[2];
        unsigned counts[2], count = 0;
        const u8 *end = stream;
        for (unsigned i = 0; eligible && i < 2; ++i) {
            if (!(shape->dispListFlags & (1u << i))) continue;
            const unsigned entries = shape->dispListSizes[i];
            const SmbitaTopology *t = smbita_scene_topology(end, entries, fmt16);
            if (!t || t->count < 3u || t->count > SCENE_MAX_VERTICES) {
                eligible = 0;
                break;
            }
            counts[count] = t->count;
            topo[count++] = t;
            end += entries * (fmt16 ? 2u : 4u);
        }
        if (eligible && count) {
            render_end_frame();
            const int accepted = smbita_gxm_rt_deform(shape, counts, count, s_ambient,
                s_lightMask, s_lightAttnFn, s_avdisp_mode_374, (shape->flags & 4u) != 0);
            if (accepted > 0) {
                const struct DrawColor color = {
                    .r=shape->materialColor.r,.g=shape->materialColor.g,.b=shape->materialColor.b,
                    .a=shape->alpha,.useVtxColor=(shape->vtxAttrs & (fmt16 ? 1u << 12 : 1u << 11)) != 0
                };
                const int textured = !(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) && shape->tevLayerCount;
                for (unsigned i = 0; i < count; ++i) {
                    float *vertices = smbita_gxm_rt_deform_reserve(i, counts[i]);
                    smbita_deform_write_vertices(vertices, topo[i], vtxBase, &color, textured, fmt16);
                }
                ++g_smbita_scene_stats[SCENE_TOPO_EMIT];
                return end;
            }
            zgx_def_cap = accepted < 0;
        }
    }
    if (smbita_scene_zero_gx_enabled() && s_scene_deform_owner == model &&
        !s_custom_material_cb && !s_avdisp_flag_320 && !s_custom_tex_mtx_on &&
        s_materialAlpha == 1.0f &&
        s_postMult[0] == 1.0f && s_postMult[1] == 1.0f && s_postMult[2] == 1.0f && s_postMult[3] == 1.0f &&
        s_postAdd[0] == 0.0f && s_postAdd[1] == 0.0f && s_postAdd[2] == 0.0f && s_postAdd[3] == 0.0f &&
        !(shape->flags & (SHAPE_FLAG_CUSTOM_BLEND_SRC | SHAPE_FLAG_CUSTOM_BLEND_DST)) &&
        &smbita_gxm_zgx_deform_has && &smbita_gxm_zgx_deform_submit && &smbita_gxm_zgx_deform_capture_begin) {
        int zgx_ok = 1;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            const struct GMATevLayer *tl = (const struct GMATevLayer *)((u8 *)model + 0x40);
            for (unsigned li = 0; li < shape->tevLayerCount && li < 3; ++li) {
                if (shape->tevLayerIdxs[li] >= model->tevLayerCount ||
                    (tl[shape->tevLayerIdxs[li]].flags &
                     (TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2))) {
                    zgx_ok = 0; break;
                }
            }
        }
        unsigned exp_draws = ((shape->dispListFlags & 1u) != 0) + ((shape->dispListFlags & 2u) != 0);
        if (zgx_ok && exp_draws > 0u) {
            render_end_frame();
            int fog_off = (shape->flags & (1u << 2)) != 0;
            if (smbita_gxm_zgx_deform_has(shape, exp_draws, s_ambient, s_lightMask, s_lightAttnFn, s_avdisp_mode_374, fog_off)) {
                const u8 *s0 = stream;
                const SmbitaTopology *topos[2] = { NULL, NULL };
                int topo_ok = 1;
                for (u32 idx = 0; idx < 2; ++idx) {
                    if (!(shape->dispListFlags & (1u << idx))) continue;
                    u32 entries = shape->dispListSizes[idx];
                    topos[idx] = smbita_scene_topology(s0, entries, fmt16);
                    if (!topos[idx] || topos[idx]->count > SCENE_MAX_VERTICES) { topo_ok = 0; break; }
                    s0 += entries * (fmt16 ? 2u : 4u);
                }
                if (topo_ok) {
                    static float s_zgx_def_stage[SCENE_MAX_VERTICES * 16];
                    int emitTex = !(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) && shape->tevLayerCount != 0;
                    int useVtxCol = fmt16 ? ((shape->vtxAttrs & (1u << 12)) != 0) : ((shape->vtxAttrs & (1u << 11)) != 0);
                    float fixed[4] = { shape->materialColor.r / 255.0f, shape->materialColor.g / 255.0f,
                                       shape->materialColor.b / 255.0f, shape->alpha / 255.0f };
                    unsigned d_idx = 0;
                    int all_ok = 1;
                    const u8 *sp = stream;
                    for (u32 idx = 0; idx < 2; ++idx) {
                        if (!(shape->dispListFlags & (1u << idx))) continue;
                        const SmbitaTopology *t = topos[idx];
                        const uint32_t *offsets = s_scene_offsets + t->first;
                        float *bulk = s_zgx_def_stage;
                        for (unsigned vi = 0; vi < t->count; ++vi, bulk += 16) {
                            const u8 *vp = vtxBase + offsets[vi];
                            if (fmt16) {
                                bulk[0] = rd_s16(vp + 0) * POS_S16_SCALE; bulk[1] = rd_s16(vp + 2) * POS_S16_SCALE; bulk[2] = rd_s16(vp + 4) * POS_S16_SCALE;
                                bulk[3] = rd_s16(vp + 6) * NRM_S16_SCALE; bulk[4] = rd_s16(vp + 8) * NRM_S16_SCALE; bulk[5] = rd_s16(vp + 10) * NRM_S16_SCALE;
                                bulk[10] = emitTex ? rd_s16(vp + 12) * TEX_S16_SCALE : -1.0f;
                                bulk[11] = emitTex ? rd_s16(vp + 14) * TEX_S16_SCALE : -1.0f;
                            } else {
                                const float *f = (const float *)vp;
                                memcpy(bulk, f, 24);
                                bulk[10] = emitTex ? f[6] : -1.0f;
                                bulk[11] = emitTex ? f[7] : -1.0f;
                            }
                            if (useVtxCol) {
                                const u8 *cp = vp + (fmt16 ? 24 : 48);
                                bulk[6] = cp[0] * (1.0f / 255.0f); bulk[7] = cp[1] * (1.0f / 255.0f);
                                bulk[8] = cp[2] * (1.0f / 255.0f); bulk[9] = cp[3] * (1.0f / 255.0f);
                            } else {
                                memcpy(bulk + 6, fixed, 16);
                            }
                            bulk[12] = bulk[13] = bulk[14] = bulk[15] = 0.0f;
                        }
                        if (!smbita_gxm_zgx_deform_submit(shape, d_idx++, s_zgx_def_stage, t->count,
                                                          s_ambient, s_lightMask, s_lightAttnFn, s_avdisp_mode_374, fog_off, s_materialAlpha)) {
                            all_ok = 0; break;
                        }
                        sp += shape->dispListSizes[idx] * (fmt16 ? 2u : 4u);
                    }
                    if (all_ok) {
                        ++g_smbita_scene_stats[SCENE_TOPO_EMIT];
                        return sp;
                    }
                }
            } else {
                smbita_gxm_zgx_deform_capture_begin(shape, s_ambient, s_lightMask, s_lightAttnFn, s_avdisp_mode_374, fog_off, s_materialAlpha);
                zgx_def_cap = 1;
            }
        }
    }
'''+dmark,1)
    dend='    return stream;'
    assert dbody.count(dend)==1
    dbody=dbody.replace(dend,'    if (zgx_def_cap && &smbita_gxm_zgx_capture_end) smbita_gxm_zgx_capture_end();\n'+dend,1)
    source=source[:a]+dbody+source[b:]
    a,_,b=function_span(source,'draw_model');body=source[a:b]
    marker='    material_begin_model(model);'
    assert body.count(marker)==1
    body=body.replace(marker,r'''
    /* Callback-built materials, traces and deformable/stitching geometry
     * preserve all original side effects and bounds behavior. */
    extern long g_mtx_trace;
    extern const struct GMAModel *smbita_whale_body_model __attribute__((weak));
    const int whale_body = &smbita_whale_body_model && smbita_whale_body_model == model &&
        smbita_scene_model_serial(model);
    s_scene_deform_owner=(model->flags&GCMF_SKIN) && !(model->flags&GCMF_EFFECTIVE) &&
                          (whale_body ||
                          (!s_custom_material_cb && !s_avdisp_flag_320 && !g_mtx_trace &&
                          (smbita_scene_model_can_cache(model) ||
                           (smbita_gxm_rt_models_enabled && smbita_gxm_rt_models_enabled() && smbita_scene_model_owned(model))))) ? model:NULL;
    /* Scrolling changes texture coordinates only. Use the static bounds,
     * but keep the indirect-material callback on every surviving shape. */
    int lava_static = s_avdisp_flag_320 && s_avdisp_flag_320 == (uintptr_t)fn_1_8010C &&
        !(model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE));
    SmbitaModelPacket *scene=((!s_custom_material_cb && (!s_avdisp_flag_320 || smbita_projected_material() || lava_static) && !g_mtx_trace) ||
                            s_shadow_model == model)?
                            smbita_scene_model_packet(model):NULL;
    int visibility=1;
    if (scene && s_shadow_model != model && smbita_gx_scene_visible)
        visibility = scene->count > 1 && smbita_gx_scene_classify ?
                     smbita_gx_scene_classify(&scene->bounds) : smbita_gx_scene_visible(&scene->bounds);
    if(!visibility) {
        ++g_smbita_scene_stats[s_scene_minimap?SCENE_MAP_MODEL_CULL:SCENE_MODEL_CULL];
        model->flags&=~0x60u;return;
    }
    int parent_inside = scene && (s_shadow_model == model || visibility == 2 || scene->count == 1);
'''+marker,1)
    opaque_loop='''        for (i = 0; i < model->opaqueShapeCount; i++) {
            if (drawOpaque)
                shape = draw_shape(model, shape);
            else
                shape = next_shape(shape);
        }'''
    assert body.count(opaque_loop)==1
    body=body.replace(opaque_loop,r'''#ifdef __vita__
        if (drawOpaque && s_shadow_model != model && world_draw_receiver(model)) {
            for (i=0;i<model->opaqueShapeCount;++i) shape=next_shape(shape);
        } else if (drawOpaque && s_shadow_model != model && world_draw_atlas(scene)) {
            shape = s_scene_shapes[scene->first + model->opaqueShapeCount - 1].next;
        } else
#endif
        if (!drawOpaque && scene && model->opaqueShapeCount > 0) {
            shape = s_scene_shapes[scene->first + model->opaqueShapeCount - 1].next;
        } else {
            int zgx_m_ok = 0, zgx_m_fog_off = 0, zgx_m_hit = 0;
            const int threaded_model = parent_inside && !s_scene_minimap && !s_custom_tex_mtx_on &&
                smbita_gxm_rt_models_enabled && smbita_gxm_rt_models_enabled() && smbita_gxm_rt_model;
            if ((smbita_scene_zero_gx_enabled() || threaded_model) && drawOpaque && scene &&
                model->opaqueShapeCount >= 2 && model->opaqueShapeCount <= 128 &&
                !s_custom_material_cb && !s_avdisp_flag_320 && !g_mtx_trace &&
                s_materialAlpha == 1.0f &&
                s_postMult[0] == 1.0f && s_postMult[1] == 1.0f && s_postMult[2] == 1.0f && s_postMult[3] == 1.0f &&
                s_postAdd[0] == 0.0f && s_postAdd[1] == 0.0f && s_postAdd[2] == 0.0f && s_postAdd[3] == 0.0f &&
                !(model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE)) &&
                &smbita_gxm_zgx_model_replay && &smbita_gxm_zgx_model_try_build) {
                zgx_m_ok = 1;
                for (u32 k = 0; k < model->opaqueShapeCount; ++k) {
                    const struct GMAShape *os = s_scene_shapes[scene->first + k].shape;
                    if (!os || (os->flags & (SHAPE_FLAG_CUSTOM_BLEND_SRC | SHAPE_FLAG_CUSTOM_BLEND_DST))) {
                        zgx_m_ok = 0;
                        break;
                    }
                    int fo = (os->flags & (1u << 2)) != 0;
                    if (k == 0) zgx_m_fog_off = fo;
                    else if (fo != zgx_m_fog_off) { zgx_m_ok = 0; break; }
                }
                if (zgx_m_ok) {
                    render_end_frame();
                    const float *custom_tm = s_custom_tex_mtx_on ? &s_custom_tex_mtx[0][0] : NULL;
                    if (threaded_model) {
                        const void *shapes[128];
                        for (u32 k = 0; k < model->opaqueShapeCount; ++k)
                            shapes[k] = s_scene_shapes[scene->first + k].shape;
                        zgx_m_hit = smbita_gxm_rt_model(shapes, model->opaqueShapeCount, s_ambient,
                            s_lightMask, s_lightAttnFn, s_avdisp_mode_374, zgx_m_fog_off);
                    } else {
                        zgx_m_hit = smbita_gxm_zgx_model_replay(model, s_ambient, s_lightMask, s_lightAttnFn,
                            s_avdisp_mode_374, zgx_m_fog_off, custom_tm, s_materialAlpha);
                    }
                    if (zgx_m_hit) shape = s_scene_shapes[scene->first + model->opaqueShapeCount - 1].next;
                }
            }
            if (!zgx_m_hit) {
                extern int smbita_gxm_particle_registered(const void *) __attribute__((weak));
                int join = drawOpaque && scene && !s_avdisp_flag_320 && s_shadow_model != model && !smbita_scene_zero_gx_enabled() &&
                           !(smbita_gxm_particle_registered && smbita_gxm_particle_registered(model));
                #ifdef __vita__
                unsigned char visible[TOWN_SHAPES];
                const TownVisibility *town=drawOpaque && s_shadow_model != model && town_enabled ? town_visibility(model,visible):NULL;
                int projected_tail = drawOpaque && scene && !town && s_shadow_model != model &&
                    model->opaqueShapeCount >= 3 && smbita_projected_material();
                #endif
                for (i = 0; i < model->opaqueShapeCount; i++) {
                    #ifdef __vita__
                    /* The leading GX material installs TEXMTX5. Try the
                     * remainder once, preserving opaque order and culling. */
                    if (projected_tail && i && !s_material_first) {
                        projected_tail = 0;
                        if (i+1 < model->opaqueShapeCount &&
                            smbita_try_ordered_model(model, scene, 1, 0, parent_inside, i)) {
                            shape = s_scene_shapes[scene->first + model->opaqueShapeCount - 1].next;
                            break;
                        }
                    }
                    if (town && !visible[i]) {
                        shape=town->next[i];
                        ++smbita_town_stats[1];
                        continue;
                    }
                    #endif
                    if (join) {
                        SmbitaShapePacket *p = s_scene_shapes + scene->first + i;
                        unsigned count = 0;
                        #ifdef __vita__
                        if (!town)
                            count = backdrop_draw_run(model, p, i, model->opaqueShapeCount - i);
                        if (!count && !town)
                            count = world_draw_material_batch(model, p, model->opaqueShapeCount - i);
                        if (!count && !town)
                            count = world_join_shapes(model, p, model->opaqueShapeCount - i, parent_inside);
                        #endif
                        if (!count)
                            count = smbita_draw_joined_shapes(model, p, model->opaqueShapeCount - i, parent_inside);
                        if (count) {
                            shape = p[count - 1].next;
                            i += count - 1;
                            continue;
                        }
                    }
                    if (drawOpaque)
                        shape = draw_shape(model, shape, scene?s_scene_shapes+scene->first+i:NULL,1,parent_inside);
                    else
                        shape = next_shape(shape);
                }
                if (zgx_m_ok && !threaded_model && !s_custom_tex_mtx_on) {
                    const void *oshapes[128];
                    for (u32 k = 0; k < model->opaqueShapeCount; ++k)
                        oshapes[k] = s_scene_shapes[scene->first + k].shape;
                    smbita_gxm_zgx_model_try_build(model, oshapes, model->opaqueShapeCount,
                                                   s_ambient, s_lightMask, s_lightAttnFn, s_avdisp_mode_374, zgx_m_fog_off);
                }
            }
        }''',1)
    marker='shape = draw_shape(model, shape);'
    assert body.count(marker)==1
    body=body.replace(marker,'shape = draw_shape(model, shape, scene?s_scene_shapes+scene->first+model->opaqueShapeCount+i:NULL,0,parent_inside);',1)
    body=body.replace('    model->flags &= ~0x60u;','    model->flags &= ~0x60u;\n    s_scene_deform_owner=NULL;',1)
    marker='    if (model->flags & (GCMF_SKIN | GCMF_EFFECTIVE)) {\n        u8 *ph'
    assert body.count(marker) == 1
    body=body.replace(marker, '''#ifdef __vita__
    if (scene && s_shadow_model != model &&
        smbita_try_ordered_model(model, scene, drawOpaque, drawTranslucent, parent_inside, 0)) {
        s_texMtx0Loaded = s_ptTexMtx0Loaded = s_ptTexMtx12Loaded = 0;
        model->flags &= ~0x60u;
        s_scene_deform_owner = NULL;
        return;
    }
#endif
    material_begin_model(model);
''' + marker, 1)
    body = body.replace('    material_begin_model(model);', '', 1)
    helper = r'''
#ifdef __vita__
extern unsigned smbita_coin_render_scope;
extern unsigned smbita_lava_fire_scope, smbita_whale_deferred_scope;
static int smbita_try_ordered_model(struct GMAModel *model, const SmbitaModelPacket *scene,
                                     int opaque, int translucent, int parent_inside, unsigned projected_first)
{
    const int coin = smbita_coin_render_scope;
    const int deferred = smbita_deferred_scope;
    const int surgical = smbita_core0_feature(SMBITA_CORE0_ORDERED_ITEMS) &&
        (coin || (deferred && (smbita_lava_fire_scope || smbita_whale_deferred_scope)));
    if (!projected_first && !surgical && !smbita_core0_feature(32768u)) return 0;
    if ((!projected_first && !coin && !deferred) || !smbita_gxm_rt_ordered_model || s_scene_minimap ||
        s_custom_material_cb || (s_avdisp_flag_320 && !projected_first) || g_mtx_trace ||
        (s_custom_tex_mtx_on && !(deferred && smbita_whale_deferred_scope)) ||
        (model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE)) ||
        !(s_materialAlpha >= 0.0f && s_materialAlpha <= 1.0f)) return 0;
    if (coin && s_materialAlpha != 1.0f) return 0;
    const unsigned first = opaque ? projected_first : model->opaqueShapeCount;
    const unsigned end = translucent ? scene->count : model->opaqueShapeCount;
    if (end <= first || end - first > 32u) return 0;
    const void *shapes[32];
    unsigned count = 0;
    int fog_off = 0;
    for (unsigned i = first; i < end; ++i) {
        const SmbitaShapePacket *packet = s_scene_shapes + scene->first + i;
        const struct GMAShape *shape = packet->shape;
        if (!shape || (shape->flags & (SHAPE_FLAG_CUSTOM_BLEND_SRC | SHAPE_FLAG_CUSTOM_BLEND_DST)) ||
            ((shape->flags & 1u) && s_materialAlpha != 1.0f)) return 0;
        if (!parent_inside && smbita_gx_scene_visible && !smbita_gx_scene_visible(&packet->bounds)) continue;
        const int fog = !!(shape->flags & 4u);
        if (count && fog != fog_off) return 0;
        fog_off = fog;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            const struct GMATevLayer *layers = (const void *)((const u8 *)model + 0x40);
            if (shape->tevLayerCount > 3) return 0;
            for (unsigned k = 0; k < shape->tevLayerCount; ++k) {
                const unsigned idx = shape->tevLayerIdxs[k];
                if (idx >= model->tevLayerCount || (layers[idx].flags &
                    (TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2)))
                    return 0;
            }
        }
        shapes[count++] = shape;
    }
    if (!count) return 0;
    int neutral = s_materialAlpha == 1.0f;
    for (unsigned c = 0; c < 4; ++c)
        neutral &= s_postMult[c] == 1.0f && s_postAdd[c] == 0.0f;
    if (projected_first && (!neutral || count < 2)) return 0;
    render_end_frame();
    const float *custom = projected_first ? smbita_gx_projection5() :
        s_custom_tex_mtx_on ? &s_custom_tex_mtx[0][0] : NULL;
    return smbita_gxm_rt_ordered_model(shapes, count, s_ambient, s_lightMask, s_lightAttnFn,
        s_avdisp_mode_374, fog_off, s_materialAlpha,
        neutral ? NULL : s_postMult, neutral ? NULL : s_postAdd,
        projected_first ? 45u : custom ? 36u : 0u, custom);
}
#endif

'''
    body=helper+body
    return source[:a]+body+source[b:]

def adapt_endian(source):
    marker='        if (model) {\n            /* per-model GXTexObj'
    assert source.count(marker)==1
    source=source.replace(marker,'        if (model) {\n            smbita_scene_model_forget((const struct GMAModel *)model);\n            /* per-model GXTexObj',1)
    return 'struct GMAModel;\nextern void smbita_scene_model_forget(const struct GMAModel *);\n'+source

CORE=r'''
void *smbita_gx_retained_texture(const GXTexObj *object) {
    if (!object || !object->tex_id || object->tex_id > (unsigned)s_ntr || object->tex_id >= TC_ID_BASE)
        return NULL;
    TexRec *record = s_tr + object->tex_id - 1u;
    if (!record->handle || record->gen != object->tex_gen || record->image != object->image_data ||
        record->w != object->width || record->h != object->height || record->fmt != object->format ||
        record->wrapS != object->wrapS || record->wrapT != object->wrapT || record->mip != object->mipmap)
        return NULL;
    record->last_used = s_tex_frame;
    return record->handle;
}

/* GMA texture scrolling updates GX_TEXMTX2. Texcoord indices and
 * texture-map slots are independent of this matrix selector. */
const float *smbita_gx_projection5(void) {
    return g_core ? &g_core->texture_matrices[5][0][0] : NULL;
}

unsigned smbita_gx_zgx_matrix_mask(unsigned selector) {
    unsigned mask=0;
    if(g_core)
        for(unsigned i=0;i<4;++i)
            if(g_core->current_tex_coord_gen[i]==selector)mask|=1u<<i;
    return mask;
}

unsigned smbita_gx_zgx_texmtx2_mask(void) {
    return smbita_gx_zgx_matrix_mask(36);
}

unsigned smbita_gx_zgx_specular_coords(void) {
    unsigned routes = 0;
    if (!g_core) return 0;
    for (unsigned i=0; i<8; ++i) {
        int post = tex_ptmtx_index(s_tg_post[i]);
        if (g_core->current_tex_coord_gen[i] == 30 && post >= 0 && post <= 2)
            routes |= (unsigned)(post + 1) << (i * 2);
    }
    return routes;
}

void smbita_gx_zgx_specular_matrices(float matrices[4][16]) {
    mtx34_to_gl(g_core->texture_matrices[0], matrices[0]);
    for (unsigned i=0; i<3; ++i) mtx34_to_gl(s_ptmtx[i], matrices[i+1]);
}

/* View cache conversion already compares the small matrices at their owner.
 * Rebuild planes only when its projection/modelview serial changes, including
 * minimap projection and every animated parent transform. Never touch TEV. */
static int smbita_scene_bounds_test(const SmbitaBounds *bounds, int classify) {
    static SmbitaViewPlanes planes;
    static unsigned view_serial;
    if(!g_core || !bounds || !bounds->valid || g_core->projection_type)return 1;
    smbita_build_view_matrices(g_core);
    if(!view_serial || view_serial!=g_smbita_view_serial) {
        smbita_bounds_planes(&planes,s_dc.mv,s_dc.proj);view_serial=g_smbita_view_serial;
    }
    return classify ? smbita_bounds_classify(bounds,&planes) : smbita_bounds_visible(bounds,&planes);
}
int smbita_gx_scene_visible(const SmbitaBounds *bounds) {
    return smbita_scene_bounds_test(bounds,0);
}
int smbita_gx_scene_classify(const SmbitaBounds *bounds) {
    return smbita_scene_bounds_test(bounds,1);
}
void smbita_gx_visible_shapes(const SmbitaBounds *bounds,unsigned count,unsigned char *visible) {
    if (!g_core || g_core->projection_type) { memset(visible,1,count); return; }
    smbita_build_view_matrices(g_core);
    SmbitaViewPlanes planes;
    smbita_bounds_planes(&planes,s_dc.mv,s_dc.proj);
    for (unsigned i=0;i<count;++i) visible[i]=(unsigned char)smbita_bounds_visible(bounds+i,&planes);
}

/* The terrain overlay is a separate draw. Reuse only the current projection
 * and viewport/scissor owners. The ordinary minimap TEV state stays live. */
extern void smbita_gxm_draw_minimap_terrain(const GxDrawCall *) __attribute__((weak));
void smbita_gx_draw_minimap_terrain(Mtx matrix, const float *vertices, unsigned count) {
    if (!g_core || !smbita_gxm_draw_minimap_terrain) return;
    gx_flush_pending(g_core);
    smbita_build_view_matrices(g_core);
    GxDrawConsts dc = {0};
    static const GxTevConsts tev = {0};
    memcpy(dc.proj, s_dc.proj, sizeof dc.proj);
    mtx34_to_gl(matrix, dc.mv);
    dc.acmp[0] = dc.acmp[1] = 7;
    GxDrawCall draw = {
        .dc = &dc, .tc = &tev, .prim = GXD_TRIANGLES, .verts = vertices, .nverts = (int)count
    };
    smbita_gxm_draw_minimap_terrain(&draw);
}

/* Lightweight live sync for Zero-GX direct submitter: updates cached view/normal
 * matrices, syncs GX lights only when g_smbita_lighting_serial changed, and
 * updates fog constants without running gxfx_build or tex_ext_build. */
int smbita_gx_sync_live_state(const GxDrawConsts **out_dc, const GxTevConsts **out_tc,
                              int need_lights, int shape_fog_off, uint8_t *out_fog_type) {
    static unsigned synced_light_serial;
    GxCore *gl = g_core;
    if (!gl) return 0;
    s_dc.acmp[0] = gl->current_alpha_compare ? gl->current_alpha_comp0 : 7;
    s_dc.acmp[1] = gl->current_alpha_compare ? gl->current_alpha_comp1 : 7;
    s_dc.acmp[2] = gl->current_alpha_op;
    s_dc.acmp[3] = gl->current_alpha_ref0 | (gl->current_alpha_ref1 << 8);
    smbita_build_view_matrices(gl);
    {
        int mv = gl->current_mtx_idx;
        if (mv < 0 || mv >= 32) mv = 0;
        smbita_mtx34_cached(s_gx.nrm[mv], s_dc.nrm, s_smbita_matrices.normal, 1024u);
    }
    if (need_lights && synced_light_serial != g_smbita_lighting_serial) {
        for (int i = 0; i < 8; ++i) {
            const GxfxLight *L = &s_gx.lights[i];
            for (int j = 0; j < 3; ++j) {
                s_tevc.lpos[i][j] = L->pos[j];
                s_tevc.ldir[i][j] = L->dir[j];
                s_tevc.lcos[i][j] = L->a[j];
                s_tevc.ldist[i][j] = L->k[j];
            }
            s_tevc.lpos[i][3] = s_tevc.ldir[i][3] = s_tevc.lcos[i][3] = s_tevc.ldist[i][3] = 0.0f;
            for (int j = 0; j < 4; ++j) s_tevc.lcol[i][j] = L->color[j] * (1.0f / 255.0f);
        }
        synced_light_serial = g_smbita_lighting_serial;
    }
    uint8_t ft = 0;
    if (s_fog_on && !shape_fog_off && s_fog_type != 0 && !(s_fog_type & 8) && gl->projection_type == 0) {
        s_dc.fog[0] = (float)s_fog_type;
        s_dc.fog[1] = s_fog_start;
        s_dc.fog[2] = s_fog_end;
        s_dc.fog[3] = 0.0f;
        ft = (uint8_t)(s_fog_type & 7);
        if (ft == 0) ft = 2;
    } else {
        s_dc.fog[0] = s_dc.fog[1] = s_dc.fog[2] = s_dc.fog[3] = 0.0f;
    }
    memcpy(s_dc.fog_color, s_fog_color, sizeof s_dc.fog_color);
    if (out_fog_type) *out_fog_type = ft;
    *out_dc = &s_dc;
    *out_tc = &s_tevc;
    return 1;
}

extern int smbita_gxm_draw_stage_atlas(GxDrawCall *, GxDrawConsts *, void *, int, int) __attribute__((weak));
extern int smbita_gxm_draw_material_batch(GxDrawCall *, void *const *, unsigned, int) __attribute__((weak));
int smbita_gx_draw_material_batch(const float *vertices, unsigned count, GXTexObj *const *objects,
                                  unsigned materials, int cull) {
    GxCore *gl = g_core;
    if (!gl || !smbita_gxm_draw_material_batch || gl->projection_type != 0) return 0;
    gx_flush_pending(gl);
    void *handles[7];
    for (unsigned i = 0; i < materials; ++i) {
        texcopy_fix_obj(objects[i]);
        handles[i] = tex_resolve(objects[i]);
        if (!handles[i]) return 0;
    }
    s_ui_eff = gx_ui_tev_eff(gl);
    gx_build_matrices(gl);
    gxfx_build(gl);
    tex_ext_build(gl);
    s_dc.mode[1] = s_ui_eff;
    GxDrawCall draw = {
        .dc = &s_dc, .tc = &s_tevc, .prim = GXD_TRIANGLES, .verts = vertices, .nverts = (int)count
    };
    return smbita_gxm_draw_material_batch(&draw, handles, materials, cull);
}
int smbita_gx_draw_stage_atlas(const float *vertices, unsigned count, void *atlas,
                              int cull, int fog_off, int addressing) {
    if (!g_core || !smbita_gxm_draw_stage_atlas) return 0;
    gx_flush_pending(g_core);
    const GxDrawConsts *live;
    const GxTevConsts *unused;
    if (!smbita_gx_sync_live_state(&live, &unused, 0, fog_off, NULL)) return 0;
    GxDrawConsts dc = {0};
    static const GxTevConsts tev = {0};
    static const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    memcpy(dc.proj, live->proj, sizeof dc.proj);
    memcpy(dc.mv, live->mv, sizeof dc.mv);
    memcpy(dc.fog, live->fog, sizeof dc.fog);
    memcpy(dc.fog_color, live->fog_color, sizeof dc.fog_color);
    memcpy(dc.texmtx[0], identity, sizeof identity);
    dc.mode[2] = 1;
    dc.acmp[0] = dc.acmp[1] = 7;
    GxDrawCall draw = {
        .dc = &dc, .tc = &tev, .prim = GXD_TRIANGLES, .verts = vertices, .nverts = (int)count
    };
    return smbita_gxm_draw_stage_atlas(&draw, &dc, atlas, cull, addressing);
}
'''

def adapt_core(source):
    source='#include "gx_bounds.h"\n'+source
    marker='unsigned g_smbita_matrix_reused;'
    assert source.count(marker)==1
    source=source.replace(marker,marker+'\nstatic unsigned g_smbita_view_serial=1;',1)
    marker='        mtx34_to_gl(m, out);\n        s_smbita_matrices.valid |= bit;'
    assert source.count(marker)==1
    source=source.replace(marker,marker+'\n        if(bit==2u)++g_smbita_view_serial;',1)
    marker='        s_smbita_matrices.valid |= 1u;'
    assert source.count(marker)==1
    source=source.replace(marker,marker+'\n        ++g_smbita_view_serial;',1)
    return source+CORE

if __name__=='__main__':
    import argparse
    from pathlib import Path
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('out',type=Path)
    a=p.parse_args();a.out.parent.mkdir(parents=True,exist_ok=True);a.out.write_text(adapt_endian(a.source.read_text()))
