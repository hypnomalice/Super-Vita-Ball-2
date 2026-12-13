/* Zero-GX direct native GXM shape cache (v5).
 *
 * Bypasses avdisp material setup, gx_core TEV/matrix rebuilds, and gxm_draw
 * shader/alpha resolution for ordinary resident static GMA shapes while
 * keeping the safe default uniform buffer ABI (zero shared-slot bindings).
 *
 * v5 fixes & gains:
 * - Snapshots per-draw 16-byte SceGxmTexture descriptors so shared textures
 *   never leak wrap/filter state or drop textures across shapes.
 * - Checks incoming gxm.blend_key so caller-set blend modes never mismatch.
 * - Supports live s_ambient scaling (unlocks pulsing-light stages like Electric).
 * - Supports live s_custom_tex_mtx (unlocks scrolling lava/water/gear textures).
 * - Uses validated byte offsets for fast memcpy uniform writes (zero SDK calls). */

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
    float base_amb[3]; /* zd->amb[c] / captured_ambient[c] */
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

static struct {
    ZeroGxEntry entries[ZGX_SLOTS];
    ZeroGxModel models[ZGX_MODELS];
    ZeroGxDraw model_pool[ZGX_MODEL_POOL];
    unsigned model_pool_used;
    ZeroGxEntry *capturing;
    unsigned tex_gen;
    unsigned hits, misses, map_hits;
    unsigned model_hits, draws_merged;
} zgx;

extern void *smbita_gx_retained_texture(const GXTexObj *) __attribute__((weak));
static unsigned retained_candidates, retained_hits, retained_captures;

extern int smbita_gx_sync_live_state(const GxDrawConsts **out_dc, const GxTevConsts **out_tc,
                                     int need_lights, int shape_fog_off, uint8_t *out_fog_type) __attribute__((weak));
extern unsigned smbita_gx_zgx_texmtx2_mask(void) __attribute__((weak));
extern unsigned smbita_gx_zgx_specular_coords(void);
extern void smbita_gx_zgx_specular_matrices(float matrices[4][16]);
void render_end_frame(void);

static void zgx_shape_base_ambient(const void *shape, float out[3]) {
    const uint8_t *raw = (const uint8_t *)shape;
    uint32_t flags = 0;
    memcpy(&flags, raw, sizeof flags);
    if (flags & (1u << 3)) {
        out[0] = raw[8] * (1.0f / 255.0f);
        out[1] = raw[9] * (1.0f / 255.0f);
        out[2] = raw[10] * (1.0f / 255.0f);
    } else {
        out[0] = out[1] = out[2] = 1.0f;
    }
}

void smbita_gxm_zgx_invalidate(void) {
    ++zgx.tex_gen;
    if (!zgx.tex_gen) zgx.tex_gen = 1u;
    zgx.capturing = NULL;
    zgx.model_pool_used = 0;
}

static void zgx_init_minimap_shader(void) {
    if (!zgx.tex_gen) zgx.tex_gen = 1u;
}

static int16_t zgx_fast_param_offset(const SceGxmProgram *prog, const SceGxmProgramParameter *p, unsigned floats) {
    if (!p) return -1;
    if (sceGxmProgramParameterGetType(p) != SCE_GXM_PARAMETER_TYPE_F32) return -2;
    unsigned words = sceGxmProgramGetDefaultUniformBufferSize(prog) / sizeof(float);
    unsigned idx = sceGxmProgramParameterGetResourceIndex(p);
    if (idx > words || floats > words - idx || idx * 4u > 32760u) return -2;
    return (int16_t)(idx * 4u);
}

static ZeroGxEntry *zgx_find(const void *shape, int depth_upd, unsigned avdisp_mode, uint8_t fog_type, uint32_t blend_key) {
    unsigned h = (unsigned)(((uintptr_t)shape >> 5) ^ ((uintptr_t)shape >> 16) ^
                            ((unsigned)depth_upd * 31u) ^ (avdisp_mode * 7u) ^ (blend_key * 13u));
    unsigned base = h & (ZGX_SLOTS - 4u);
    for (unsigned i = 0; i < 4u; ++i) {
        ZeroGxEntry *e = &zgx.entries[base + i];
        if (e->shape == shape && e->depth_upd == depth_upd && e->avdisp_mode == avdisp_mode &&
            e->fog_type == fog_type && e->in_blend_key == blend_key)
            return e;
    }
    return NULL;
}

static ZeroGxEntry *zgx_alloc_slot(const void *shape, int depth_upd, unsigned avdisp_mode, uint8_t fog_type, uint32_t blend_key) {
    unsigned h = (unsigned)(((uintptr_t)shape >> 5) ^ ((uintptr_t)shape >> 16) ^
                            ((unsigned)depth_upd * 31u) ^ (avdisp_mode * 7u) ^ (blend_key * 13u));
    unsigned base = h & (ZGX_SLOTS - 4u);
    ZeroGxEntry *victim = &zgx.entries[base];
    for (unsigned i = 0; i < 4u; ++i) {
        ZeroGxEntry *e = &zgx.entries[base + i];
        if (e->shape == shape && e->depth_upd == depth_upd && e->avdisp_mode == avdisp_mode &&
            e->fog_type == fog_type && e->in_blend_key == blend_key)
            return e;
        if (!e->shape || e->tex_gen != zgx.tex_gen || e->vbo_gen != gxm.static_vbo_generation)
            victim = e;
    }
    return victim;
}

static SceGxmCullMode zgx_cull_mode(int gx_cull) {
    /* Must match apply_depth_cull(): GL_CW + negative y_scale */
    if (gx_cull == GX_CULL_NONE)  return SCE_GXM_CULL_NONE;
    if (gx_cull == GX_CULL_FRONT) return SCE_GXM_CULL_CW;
    return SCE_GXM_CULL_CCW;
}

static void zgx_record_draw(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                            const GxDrawCall *d, const GxDrawConsts *c, const GxTevConsts *t) {
    ZeroGxEntry *e = zgx.capturing;
    if (!e || e->failed) return;
    if (rt_enabled) {
        const int depth_mismatch = gxm.depth_cmp != e->depth_cmp ||
            gxm.depth_func != e->depth_func || gxm.depth_upd != e->depth_upd;
        const int fog_mismatch = (c->fog[0] >= 0.5f) != (e->fog_type != 0);
        if (depth_mismatch || fog_mismatch) {
            if (smbita_core0_audit) {
                static unsigned messages;
                if (messages++ < 20) {
                    char row[180];
                    int n = snprintf(row, sizeof row,
                        "NEXT_ZGX_STATE depth=%d/%d/%d wanted=%d/%d/%d fog=%.0f wanted_fog=%u",
                        gxm.depth_cmp, gxm.depth_func, gxm.depth_upd, e->depth_cmp,
                        e->depth_func, e->depth_upd, (double)c->fog[0], e->fog_type);
                    if (n > 0 && (size_t)n < sizeof row) smbita_frame_log_submit(row, (size_t)n);
                }
            }
            e->failed = depth_mismatch ? 1 : 8;
            return;
        }
    }
    if (memcmp(c->acmp, e->acmp, sizeof e->acmp) != 0) {
        e->failed = 2; /* alpha compare */
        return;
    }
    if (!e->is_deform) {
        uintptr_t va = (uintptr_t)d->verts, base = (uintptr_t)gxm.static_vbo.ptr;
        if (!base || va < base || va - base >= gxm.static_vbo_pos) {
            e->failed = 3; /* transient geometry */
            return;
        }
    }
    if (d->rects ||
        !c->mode[0] || c->mode[1] || t->misc[1] ||
        (ve->post_mask && !e->specular) ||
        (ve->texmtx_mask & ~15u) != 0 || e->draw_count >= ZGX_MAX_DRAWS) {
        e->failed = 4; /* unsupported shader or draw */
        return;
    }
    uint16_t specular_coords = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (!(ve->post_mask & (1u << i))) continue;
        const unsigned route = (rt_specular_coords >> (i * 2)) & 3u;
        if (!route || !(e->specular & (route == 1 ? 1u : 2u))) {
            e->failed = 4;
            return;
        }
        specular_coords |= route << (i * 2);
    }
    if (e->retained_texture &&
        (fe->tex_mask != 2 || gxm.bound[1] != e->retained_texture ||
         gxm.bound[1]->min_alpha != 255 || !gxm.depth_cmp || !gxm.depth_upd ||
         gxm.depth_cmp != e->depth_cmp || gxm.depth_func != e->depth_func ||
         !(ve->key.depth_clamp & SMBITA_VERTEX_CLIP_VERSION) ||
         (ve->key.depth_clamp & ~3u))) {
        e->failed = 4;
        return;
    }

    ZeroGxDraw *zd = &e->draws[e->draw_count];
    memset(zd, 0, sizeof *zd);
    zd->ve = ve;
    zd->fe = fe;
    zd->fp = fp;
    zd->tex_mask = fe->tex_mask;
    for (unsigned i = 0; i < 8; ++i) {
        zd->tex[i] = gxm.bound[i];
        if (fe->tex_mask & (1u << i)) {
            if (!gxm.bound[i]) { e->failed = 5; return; }
            zd->tex_desc[i] = gxm.bound[i]->gxm_tex;
        }
    }
    zd->vbo = e->is_deform ? NULL : d->verts;
    zd->nverts = (unsigned)d->nverts;
    zd->prim = d->prim;
    zd->cull_gx = gxm.cull_mode;
    zd->no_cull = d->no_cull;
    zd->needs_lights = (uint8_t)(ve->n_lpos || ve->n_ldir || ve->n_lcos || ve->n_ldist || ve->n_lcol);
    if (zd->needs_lights) e->needs_lights = 1;
    zd->texmtx_mask = ve->texmtx_mask;
    zd->specular_coords = specular_coords;
    if (rt_enabled) zd->scroll_texmtx_mask = zd->texmtx_mask & rt_texmtx2_mask;
    else if (smbita_gx_zgx_texmtx2_mask)
        zd->scroll_texmtx_mask = zd->texmtx_mask & smbita_gx_zgx_texmtx2_mask();
    memcpy(zd->mat, t->mat, sizeof zd->mat);
    memcpy(zd->amb, t->amb, sizeof zd->amb);

    /* Pre-compute ambient scale factor directly from the GMA shape header so
     * pulsing-ambient stages (e.g. Electric) stay scalable even when a channel
     * of captured s_ambient is 0.0f. Fall back to non-scalable if a draw wrote
     * an unexpected GXSetChanAmbColor value. */
    zd->amb_scalable = 1;
    if (!ve->u_amb) {
        zd->base_amb[0] = zd->base_amb[1] = zd->base_amb[2] = 0.0f;
    } else {
        for (unsigned ch = 0; ch < 3u; ++ch) {
            float expected = e->shape_base_amb[ch] * e->ambient[ch];
            if (expected < 0.0f) expected = 0.0f;
            else if (expected > 1.0f) expected = 1.0f;
            float diff = zd->amb[ch] - expected;
            if (diff < 0.0f) diff = -diff;
            if (diff <= 0.01f) {
                zd->base_amb[ch] = e->shape_base_amb[ch];
            } else if (e->ambient[ch] > 1e-4f) {
                zd->base_amb[ch] = zd->amb[ch] / e->ambient[ch];
            } else {
                zd->base_amb[ch] = 0.0f;
                zd->amb_scalable = 0;
            }
        }
    }
    if (!zd->amb_scalable) e->amb_scalable = 0;

    zd->v_mat_off = zgx_fast_param_offset(ve->prog, ve->u_mat, 4u);
    zd->v_amb_off = zgx_fast_param_offset(ve->prog, ve->u_amb, 4u);
    for (unsigned i = 0; i < 4u; ++i) {
        zd->v_texmtx_off[i] = (ve->texmtx_mask & (1u << i)) ? zgx_fast_param_offset(ve->prog, ve->u_texmtx[i], 16u) : -1;
        if (ve->texmtx_mask & (1u << i)) memcpy(zd->texmtx[i], c->texmtx[i], sizeof zd->texmtx[i]);
    }
    zd->fog_off = zgx_fast_param_offset(fe->prog, fe->u_fog, 4u);
    zd->fog_col_off = zgx_fast_param_offset(fe->prog, fe->u_fog_color, 4u);

    if (fe->has_unifs) {
        const unsigned bytes = sceGxmProgramGetDefaultUniformBufferSize(fe->prog);
        if (!bytes || bytes > sizeof zd->frag_blob || !fe->uniforms.count) {
            e->failed = 6;
            return;
        }
        for (unsigned i = 0; i < fe->uniforms.count; ++i) {
            const UniformCopy *u = &fe->uniforms.copy[i];
            if (!u->fast || u->destination_offset + u->count * sizeof(float) > bytes) {
                e->failed = 6;
                return;
            }
        }
        zd->frag_bytes = bytes;
        memset(zd->frag_blob, 0, zd->frag_bytes);
        const UniformPlan *plan = &fe->uniforms;
        for (unsigned i = 0; i < plan->count; ++i) {
            const UniformCopy *u = &plan->copy[i];
            const void *src = NULL;
            float pair[2];
            switch (u->source) {
            case UNIFORM_DRAW:
                src = (const char *)c + u->source_offset;
                break;
            case UNIFORM_TEV:
                src = (const char *)t + u->source_offset;
                break;
            case UNIFORM_ALPHA_REFS:
                pair[0] = (float)(c->acmp[3] & 255);
                pair[1] = (float)((c->acmp[3] >> 8) & 255);
                src = pair;
                break;
            case UNIFORM_ALPHA_THRESHOLD:
                pair[0] = smbita_gx_alpha_threshold(c);
                pair[1] = 0.0f;
                src = pair;
                break;
            case UNIFORM_TEXTURE_SIZE: {
                const GxmTexture *tx = gxm.bound[u->source_offset];
                pair[0] = tx ? (float)tx->w : 1.0f;
                pair[1] = tx ? (float)tx->h : 1.0f;
                src = pair;
                break;
            }
            default:
                e->failed = 6;
                return;
            }
            memcpy((char *)zd->frag_blob + u->destination_offset, src, u->count * sizeof(float));
        }
    }
    ++e->draw_count;
}

static unsigned zgx_current_render_policy(void) {
    return smbita_render_policy(main_game_render, 1, diagnostic.pass,
        stage_probe.enabled && !stage_probe.live && stage_probe.active,
        stage_probe.active ? stage_probe.passes[stage_probe.pass].render : STAGE_RENDER_NORMAL);
}

static void zgx_capture_begin_impl(const void *shape, const float ambient[3],
                                   unsigned light_mask, int light_attn, unsigned avdisp_mode,
                                   int shape_fog_off, float mat_alpha, int is_deform) {
    zgx.capturing = NULL;
    if (!gxm.ready || !shape || mat_alpha != 1.0f || diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (!alpha_audit.captured && alpha_audit.stage_frames == 90 && stage_probe.in_stage1))
        return;
    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state || !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t))
        return;
    ZeroGxEntry *e = zgx_alloc_slot(shape, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    memset(e, 0, sizeof *e);
    e->shape = shape;
    e->vbo_gen = gxm.static_vbo_generation;
    e->tex_gen = zgx.tex_gen;
    e->render_policy = zgx_current_render_policy();
    e->light_mask = light_mask;
    e->light_attn = light_attn;
    e->avdisp_mode = avdisp_mode;
    e->in_blend_key = gxm.blend_key;
    e->depth_cmp = gxm.depth_cmp;
    e->depth_func = gxm.depth_func;
    e->depth_upd = gxm.depth_upd;
    e->amb_scalable = 1;
    e->is_deform = (uint8_t)(is_deform != 0);
    memcpy(e->acmp, dc->acmp, sizeof e->acmp);
    memcpy(e->ambient, ambient, sizeof e->ambient);
    zgx_shape_base_ambient(shape, e->shape_base_amb);
    e->fog_type = fog_t;
    zgx.capturing = e;
}

void smbita_gxm_zgx_capture_begin(const void *shape, const float ambient[3],
                                  unsigned light_mask, int light_attn, unsigned avdisp_mode,
                                  int shape_fog_off, float mat_alpha) {
    if (rt_enabled) return;
    zgx_capture_begin_impl(shape, ambient, light_mask, light_attn, avdisp_mode, shape_fog_off, mat_alpha, 0);
}

void smbita_gxm_zgx_deform_capture_begin(const void *shape, const float ambient[3],
                                         unsigned light_mask, int light_attn, unsigned avdisp_mode,
                                         int shape_fog_off, float mat_alpha) {
    if (rt_enabled) return;
    zgx_capture_begin_impl(shape, ambient, light_mask, light_attn, avdisp_mode, shape_fog_off, mat_alpha, 1);
}

void smbita_gxm_zgx_capture_end(void) {
    if (rt_enabled) { rt_zgx_finish_capture(); return; }
    ZeroGxEntry *e = zgx.capturing;
    if (e && !e->failed) render_end_frame();
    if (zgx.capturing != e) return;
    zgx.capturing = NULL;
    if (!e) return;
    if (!e->failed && e->draw_count > 0) e->ready = 1;
    else e->shape = NULL;
}

static void zgx_write_f32(void *buf, int16_t off, const SceGxmProgramParameter *param,
                          const float *src, unsigned count) {
    if (off >= 0) memcpy((char *)buf + off, src, count * sizeof(float));
    else if (param) sceGxmSetUniformDataF(buf, param, 0, count, src);
}

static const float *zgx_texture_matrix(const ZeroGxDraw *draw, unsigned coord,
                                       const float *scroll) {
    return scroll && (draw->scroll_texmtx_mask & (1u << coord)) ? scroll : draw->texmtx[coord];
}

static void zgx_upload_vertex_uniforms(const VertEntry *ve, void *vb,
                                       const GxDrawConsts *dc, const GxTevConsts *tc,
                                       const ZeroGxDraw *zd, const float ambient[3],
                                       int amb_changed, const float *custom_tm_gl, const float *specular) {
    uniform_plan_upload(&ve->uniforms, vb, dc, tc, zd->tex);
    if (ve->u_mat) zgx_write_f32(vb, zd->v_mat_off, ve->u_mat, zd->mat, 4u);
    if (ve->u_amb) {
        if (amb_changed) {
            float live_amb[4];
            for (unsigned ch = 0; ch < 3u; ++ch) {
                float v = zd->base_amb[ch] * ambient[ch];
                if (v < 0.0f) v = 0.0f;
                else if (v > 1.0f) v = 1.0f;
                live_amb[ch] = v;
            }
            live_amb[3] = zd->amb[3];
            zgx_write_f32(vb, zd->v_amb_off, ve->u_amb, live_amb, 4u);
        } else {
            zgx_write_f32(vb, zd->v_amb_off, ve->u_amb, zd->amb, 4u);
        }
    }
    for (unsigned i = 0; i < 4u; ++i) {
        if ((zd->texmtx_mask & (1u << i)) && ve->u_texmtx[i]) {
            const float *tm = specular && ((zd->specular_coords >> (2 * i)) & 3u)
                ? specular : zgx_texture_matrix(zd, i, custom_tm_gl);
            zgx_write_f32(vb, zd->v_texmtx_off[i], ve->u_texmtx[i], tm, 16u);
        }
    }
    if (specular) for (unsigned i = 0; i < 8; ++i) {
        const unsigned route = (zd->specular_coords >> (2 * i)) & 3u;
        if (route) zgx_write_f32(vb, -1, ve->u_post[i], specular + route * 16, 16u);
    }
}

static int zgx_submit_draws(const ZeroGxDraw *draws, unsigned count, const GxDrawConsts *dc,
                            const GxTevConsts *tc, const float ambient[3],
                            int amb_changed, const float *custom_tex_mtx, int threaded,
                            const float *specular) {
    float custom_tm_gl[16];
    const float *tm_override = NULL;
    if (custom_tex_mtx) {
        /* Convert GC 3x4 row-major texmtx to GL 4x4 column-major */
        custom_tm_gl[0]  = custom_tex_mtx[0]; custom_tm_gl[1]  = custom_tex_mtx[4]; custom_tm_gl[2]  = custom_tex_mtx[8];  custom_tm_gl[3]  = 0.0f;
        custom_tm_gl[4]  = custom_tex_mtx[1]; custom_tm_gl[5]  = custom_tex_mtx[5]; custom_tm_gl[6]  = custom_tex_mtx[9];  custom_tm_gl[7]  = 0.0f;
        custom_tm_gl[8]  = custom_tex_mtx[2]; custom_tm_gl[9]  = custom_tex_mtx[6]; custom_tm_gl[10] = custom_tex_mtx[10]; custom_tm_gl[11] = 0.0f;
        custom_tm_gl[12] = custom_tex_mtx[3]; custom_tm_gl[13] = custom_tex_mtx[7]; custom_tm_gl[14] = custom_tex_mtx[11]; custom_tm_gl[15] = 1.0f;
        tm_override = custom_tm_gl;
    }

    flush_batch();
    ensure_scene(0);
    if (!gxm.in_scene) return 0;

    int cur_cull = gxm.cull_mode;
    int cull_dirty = 0;
    const int whale_sample = whale_probe_active();
    for (unsigned idx = 0; idx < count; ++idx) {
        const ZeroGxDraw *zd = &draws[idx];
        if (threaded == 1) {
            int known;
            if (!static_geometry_visible(zd->vbo, zd->nverts, dc->mv, dc->proj, &known))
                continue;
        }
        SceGxmPrimitiveType type;
        unsigned used = 0;
        unsigned icount = gxm_draw_index_count(zd->prim, zd->nverts, &type, &used);
        if (!icount) continue;

        if (gxm.bound_vp != zd->ve->vprog) { sceGxmSetVertexProgram(gxm.ctx, zd->ve->vprog); gxm.bound_vp = zd->ve->vprog; }
        if (gxm.bound_fp != zd->fp) { sceGxmSetFragmentProgram(gxm.ctx, zd->fp); gxm.bound_fp = zd->fp; }

        int want_cull = zd->no_cull ? GX_CULL_NONE : zd->cull_gx;
        if (want_cull != cur_cull) {
            sceGxmSetCullMode(gxm.ctx, zgx_cull_mode(want_cull));
            cur_cull = want_cull;
            cull_dirty = 1;
        }

        void *vb = NULL;
        int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
        if (rc < 0 || !vb) { gxm_fail("ZGX ReserveVUB", rc < 0 ? rc : -1); break; }
        zgx_upload_vertex_uniforms(zd->ve, vb, dc, tc, zd, ambient, amb_changed, tm_override, specular);

        if (zd->frag_bytes) {
            void *fb = NULL;
            rc = sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
            if (rc < 0 || !fb) { gxm_fail("ZGX ReserveFUB", rc < 0 ? rc : -1); break; }
            memcpy(fb, zd->frag_blob, zd->frag_bytes);
            if (zd->fe->u_fog) zgx_write_f32(fb, zd->fog_off, zd->fe->u_fog, dc->fog, 4u);
            if (zd->fe->u_fog_color) zgx_write_f32(fb, zd->fog_col_off, zd->fe->u_fog_color, dc->fog_color, 4u);
            ++uniform_fast_uploads;
        }

        for (uint8_t tm = zd->tex_mask; tm; ) {
            int i = __builtin_ctz(tm);
            tm &= (uint8_t)(tm - 1u);
            sceGxmSetFragmentTexture(gxm.ctx, (uint32_t)i, &zd->tex_desc[i]);
            gxm.bound_gxm_tex[i] = NULL;
        }

        sceGxmSetVertexStream(gxm.ctx, 0, zd->vbo);
        const void *indices = (zd->prim == GXD_QUADS) ? gxm.idx_quad.ptr : gxm.idx_linear.ptr;
        rc = sceGxmDraw(gxm.ctx, type, SCE_GXM_INDEX_FORMAT_U16, indices, icount);
        if (rc < 0) { gxm_fail("ZGX sceGxmDraw", rc); break; }
        if (whale_sample) whale_probe_draw(zd->ve, zd->fe, dc, NULL, zd->tex, zd->vbo, used);

        gxm.cur_fverts += used;
        if (threaded == 2) {
            ++gxm.prof_dyn_hits;
            gxm.prof_dynamic_vertices += used;
            ++gxm.prof_dynamic_submits;
            gxm.prof_dynamic_submit_vertices += used;
        } else {
            ++gxm.prof_static_hits;
            gxm.prof_static_vertices += used;
            ++gxm.prof_static_submits;
            gxm.prof_static_submit_vertices += used;
        }
        ++gxm.draws;
        ++gxm.prof_draws;
    }

    if (cull_dirty) apply_depth_cull();
    ++zgx.hits;
    return 1;
}

static int zgx_replay_impl(const void *shape, const float ambient[3],
                          unsigned light_mask, int light_attn, unsigned avdisp_mode,
                          int shape_fog_off, const float *custom_tex_mtx, float mat_alpha,
                          const GxmTexture *retained_texture) {
    if (!gxm.ready || !shape || mat_alpha != 1.0f || diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (!alpha_audit.captured && alpha_audit.stage_frames == 90 && stage_probe.in_stage1))
        return 0;
    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state ||
        !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t)) {
        ++zgx.misses;
        return 0;
    }
    ZeroGxEntry *e = zgx_find(shape, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    if (!e || !e->ready || e->is_deform || e->retained_texture != retained_texture ||
        e->vbo_gen != gxm.static_vbo_generation || e->tex_gen != zgx.tex_gen ||
        e->light_mask != light_mask || e->light_attn != light_attn ||
        e->depth_cmp != gxm.depth_cmp || e->depth_func != gxm.depth_func ||
        memcmp(e->acmp, dc->acmp, sizeof e->acmp) != 0) {
        ++zgx.misses;
        return 0;
    }
    if (retained_texture) {
        for (unsigned i = 0; i < e->draw_count; ++i) {
            if (memcmp(&e->draws[i].tex_desc[1], &retained_texture->gxm_tex,
                       sizeof retained_texture->gxm_tex)) return 0;
        }
    }
    int amb_changed = (memcmp(e->ambient, ambient, sizeof e->ambient) != 0);
    if (amb_changed && !e->amb_scalable) { ++zgx.misses; return 0; }
    const unsigned policy = zgx_current_render_policy();
    if (e->render_policy != policy) { ++zgx.misses; return 0; }
    if (e->needs_lights)
        smbita_gx_sync_live_state(&dc, &tc, 1, shape_fog_off, &fog_t);

    return zgx_submit_draws(e->draws, e->draw_count, dc, tc, ambient, amb_changed, custom_tex_mtx, 0, NULL);
}

int smbita_gxm_zgx_replay(const void *shape, const float ambient[3],
                          unsigned light_mask, int light_attn, unsigned avdisp_mode,
                          int shape_fog_off, const float *custom_tex_mtx, float mat_alpha) {
    if (rt_enabled) return 0;
    return zgx_replay_impl(shape, ambient, light_mask, light_attn, avdisp_mode,
                          shape_fog_off, custom_tex_mtx, mat_alpha, NULL);
}

int smbita_gxm_retained_shape(const void *shape, const void *object, const float ambient[3],
                              unsigned light_mask, int light_attn, unsigned avdisp_mode, int fog_off) {
    if (!smbita_gx_retained_texture || !gxm.depth_cmp || !gxm.depth_upd || gear_scope ||
        background.active || stage_probe.active) return 0;
    const GxmTexture *texture = smbita_gx_retained_texture(object);
    if (!texture || texture->min_alpha != 255) return 0;
    ++retained_candidates;
    render_end_frame();
    if (zgx_replay_impl(shape, ambient, light_mask, light_attn, avdisp_mode,
                        fog_off, NULL, 1, texture)) {
        ++retained_hits;
        return 1;
    }
    zgx_capture_begin_impl(shape, ambient, light_mask, light_attn, avdisp_mode, fog_off, 1, 0);
    if (!zgx.capturing) return 0;
    zgx.capturing->retained_texture = texture;
    ++retained_captures;
    return -1;
}

static void retained_report(void) {
    if (!(smbita_scene_quality_mask() & SMBITA_RETAINED_WORLD)) return;
    char line[160];
    int n = snprintf(line, sizeof line, "GXM retained_world frame=%u eligible=%u hits=%u captures=%u",
                     gxm.prof_frames, retained_candidates, retained_hits, retained_captures);
    if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, n);
    retained_candidates = retained_hits = retained_captures = 0;
}

int smbita_gxm_zgx_minimap_replay(const void *shape, const float tint[4], int blended) {
    (void)shape; (void)tint; (void)blended;
    return 0;
}

/* ---- ZeroGxModel: intra-model static shape merging + 1-call opaque replay ---- */

static ZeroGxModel *zgx_model_find(const void *model, int depth_upd, unsigned avdisp_mode,
                                   uint8_t fog_type, uint32_t blend_key) {
    unsigned h = (unsigned)(((uintptr_t)model >> 5) ^ ((uintptr_t)model >> 16) ^
                            ((unsigned)depth_upd * 31u) ^ (avdisp_mode * 7u) ^ (blend_key * 13u));
    unsigned base = h & (ZGX_MODELS - 4u);
    for (unsigned i = 0; i < 4u; ++i) {
        ZeroGxModel *m = &zgx.models[base + i];
        if (m->model == model && m->depth_upd == depth_upd && m->avdisp_mode == avdisp_mode &&
            m->fog_type == fog_type && m->in_blend_key == blend_key)
            return m;
    }
    return NULL;
}

static ZeroGxModel *zgx_model_alloc(const void *model, int depth_upd, unsigned avdisp_mode,
                                    uint8_t fog_type, uint32_t blend_key) {
    unsigned h = (unsigned)(((uintptr_t)model >> 5) ^ ((uintptr_t)model >> 16) ^
                            ((unsigned)depth_upd * 31u) ^ (avdisp_mode * 7u) ^ (blend_key * 13u));
    unsigned base = h & (ZGX_MODELS - 4u);
    ZeroGxModel *victim = &zgx.models[base];
    for (unsigned i = 0; i < 4u; ++i) {
        ZeroGxModel *m = &zgx.models[base + i];
        if (m->model == model && m->depth_upd == depth_upd && m->avdisp_mode == avdisp_mode &&
            m->fog_type == fog_type && m->in_blend_key == blend_key)
            return m;
        if (!m->model || m->tex_gen != zgx.tex_gen || m->vbo_gen != gxm.static_vbo_generation)
            victim = m;
    }
    return victim;
}

static int zgx_draws_mergeable(const ZeroGxDraw *a, const ZeroGxDraw *b) {
    if (a->ve != b->ve || a->fp != b->fp || a->prim != b->prim ||
        a->cull_gx != b->cull_gx || a->no_cull != b->no_cull ||
        a->tex_mask != b->tex_mask || a->frag_bytes != b->frag_bytes ||
        a->texmtx_mask != b->texmtx_mask || a->scroll_texmtx_mask != b->scroll_texmtx_mask)
        return 0;
    if (a->prim != GXD_TRISTRIP && a->prim != GXD_TRIANGLES && a->prim != GXD_QUADS)
        return 0;
    if (memcmp(a->mat, b->mat, sizeof a->mat) != 0 ||
        memcmp(a->amb, b->amb, sizeof a->amb) != 0 ||
        memcmp(a->base_amb, b->base_amb, sizeof a->base_amb) != 0)
        return 0;
    if (a->frag_bytes && memcmp(a->frag_blob, b->frag_blob, a->frag_bytes) != 0)
        return 0;
    for (uint8_t tm = a->tex_mask; tm; ) {
        int i = __builtin_ctz(tm);
        tm &= (uint8_t)(tm - 1u);
        if (memcmp(&a->tex_desc[i], &b->tex_desc[i], sizeof(SceGxmTexture)) != 0)
            return 0;
    }
    for (unsigned i = 0; i < 4u; ++i) {
        if ((a->texmtx_mask & (1u << i)) &&
            memcmp(a->texmtx[i], b->texmtx[i], sizeof a->texmtx[i]) != 0)
            return 0;
    }
    return 1;
}

static unsigned zgx_merge_run_end(const ZeroGxDraw *const *draws, unsigned begin,
                                  unsigned count) {
    unsigned end = begin + 1u;
    while (end < count && zgx_draws_mergeable(draws[begin], draws[end])) ++end;
    return end;
}

void smbita_gxm_zgx_model_try_build(const void *model, const void *const *shapes, unsigned shape_count,
                                    const float ambient[3], unsigned light_mask, int light_attn,
                                    unsigned avdisp_mode, int shape_fog_off) {
    if (rt_enabled) return;
    if (!gxm.ready || !model || !shapes || shape_count < 2u || shape_count > 128u ||
        diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM))
        return;

    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state || !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t))
        return;

    ZeroGxModel *existing = zgx_model_find(model, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    if (existing && existing->vbo_gen == gxm.static_vbo_generation && existing->tex_gen == zgx.tex_gen &&
        memcmp(existing->acmp, dc->acmp, sizeof existing->acmp) == 0 &&
        (existing->ready || existing->failed))
        return;

    const unsigned policy = zgx_current_render_policy();
    const ZeroGxDraw *raw[256];
    unsigned raw_count = 0;
    uint8_t needs_lights = 0;
    uint8_t amb_scalable = 1;

    for (unsigned i = 0; i < shape_count; ++i) {
        ZeroGxEntry *se = zgx_find(shapes[i], gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
        if (!se || !se->ready || se->is_deform || se->vbo_gen != gxm.static_vbo_generation || se->tex_gen != zgx.tex_gen ||
            se->light_mask != light_mask || se->light_attn != light_attn ||
            se->depth_cmp != gxm.depth_cmp || se->depth_func != gxm.depth_func ||
            memcmp(se->acmp, dc->acmp, sizeof se->acmp) != 0 ||
            se->render_policy != policy || raw_count + se->draw_count > 256u) {
            return; /* Wait until all opaque shapes are captured in the same state */
        }
        if (se->needs_lights) needs_lights = 1;
        if (!se->amb_scalable) amb_scalable = 0;
        for (unsigned d = 0; d < se->draw_count; ++d)
            raw[raw_count++] = &se->draws[d];
    }
    if (raw_count < 2u || raw_count > ZGX_MODEL_POOL - zgx.model_pool_used) return;

    ZeroGxModel *m = zgx_model_alloc(model, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    memset(m, 0, sizeof *m);
    m->model = model;
    m->vbo_gen = gxm.static_vbo_generation;
    m->tex_gen = zgx.tex_gen;
    m->render_policy = policy;
    m->light_mask = light_mask;
    m->light_attn = light_attn;
    m->avdisp_mode = avdisp_mode;
    m->in_blend_key = gxm.blend_key;
    m->depth_cmp = gxm.depth_cmp;
    m->depth_func = gxm.depth_func;
    m->depth_upd = gxm.depth_upd;
    memcpy(m->acmp, dc->acmp, sizeof m->acmp);
    memcpy(m->ambient, ambient, sizeof m->ambient);
    m->fog_type = fog_t;
    m->shape_fog_off = (uint8_t)(shape_fog_off != 0);
    m->needs_lights = needs_lights;
    m->amb_scalable = amb_scalable;
    m->orig_draw_count = (uint16_t)raw_count;
    m->first_draw = (uint16_t)zgx.model_pool_used;

    unsigned out_count = 0;

    /* Even opaque GMA layers can overlap at equal depth. Keep their original
     * order and only coalesce adjacent compatible draws. */
    for (unsigned i = 0; i < raw_count;) {
        unsigned end = zgx_merge_run_end(raw, i, raw_count);

        if (end == i + 1u) {
            zgx.model_pool[zgx.model_pool_used++] = *raw[i++];
            ++out_count;
            continue;
        }

        /* Split a compatible run into chunks addressable by the U16 indices. */
        while (i < end) {
            unsigned start = i;
            unsigned total_v = 0;
            int prim = raw[start]->prim;
            while (i < end) {
                const ZeroGxDraw *d = raw[i];
                unsigned nv = d->nverts;
                if (prim == GXD_TRIANGLES) nv -= nv % 3u;
                else if (prim == GXD_QUADS) nv -= nv % 4u;
                if (nv < 3u) { ++i; continue; }
                unsigned extra = (prim == GXD_TRISTRIP && total_v > 0u) ? ((total_v & 1u) ? 3u : 2u) : 0u;
                if (total_v > 0u && total_v + extra + nv > GXM_INDEX_VERTICES) break;
                total_v += extra + nv;
                ++i;
            }
            if (!total_v) continue;

            if (i - start == 1u) {
                zgx.model_pool[zgx.model_pool_used++] = *raw[start];
                ++out_count;
                continue;
            }

            uint8_t *dst_vbo = (uint8_t *)smbita_gxm_alloc_static_vbo((size_t)total_v * 64u);
            if (!dst_vbo) {
                /* Static VBO full: fall back to unmerged copies for this chunk */
                for (unsigned k = start; k < i; ++k) {
                    zgx.model_pool[zgx.model_pool_used++] = *raw[k];
                    ++out_count;
                }
                continue;
            }

            unsigned written = 0;
            for (unsigned k = start; k < i; ++k) {
                const ZeroGxDraw *d = raw[k];
                unsigned nv = d->nverts;
                if (prim == GXD_TRIANGLES) nv -= nv % 3u;
                else if (prim == GXD_QUADS) nv -= nv % 4u;
                if (nv < 3u) continue;
                const uint8_t *src = (const uint8_t *)d->vbo;
                if (prim == GXD_TRISTRIP && written > 0u) {
                    /* Degenerate join preserving triangle winding parity */
                    unsigned dup_last = (written & 1u) ? 2u : 1u;
                    const uint8_t *last_v = dst_vbo + (size_t)(written - 1u) * 64u;
                    while (dup_last--) {
                        memcpy(dst_vbo + (size_t)written * 64u, last_v, 64u);
                        ++written;
                    }
                    memcpy(dst_vbo + (size_t)written * 64u, src, 64u);
                    ++written;
                }
                memcpy(dst_vbo + (size_t)written * 64u, src, (size_t)nv * 64u);
                written += nv;
            }

            ZeroGxDraw merged = *raw[start];
            merged.vbo = dst_vbo;
            merged.nverts = written;
            zgx.model_pool[zgx.model_pool_used++] = merged;
            ++out_count;
        }
    }

    m->draw_count = (uint16_t)out_count;
    m->ready = (out_count > 0u);
}

int smbita_gxm_zgx_model_replay(const void *model, const float ambient[3],
                                unsigned light_mask, int light_attn, unsigned avdisp_mode,
                                int shape_fog_off, const float *custom_tex_mtx, float mat_alpha) {
    if (rt_enabled) return 0;
    if (!gxm.ready || !model || mat_alpha != 1.0f || diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (!alpha_audit.captured && alpha_audit.stage_frames == 90 && stage_probe.in_stage1))
        return 0;

    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state || !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t))
        return 0;

    ZeroGxModel *m = zgx_model_find(model, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    if (!m || !m->ready || m->vbo_gen != gxm.static_vbo_generation || m->tex_gen != zgx.tex_gen ||
        m->light_mask != light_mask || m->light_attn != light_attn ||
        m->depth_cmp != gxm.depth_cmp || m->depth_func != gxm.depth_func ||
        memcmp(m->acmp, dc->acmp, sizeof m->acmp) != 0 ||
        m->shape_fog_off != (uint8_t)(shape_fog_off != 0))
        return 0;

    int amb_changed = (memcmp(m->ambient, ambient, sizeof m->ambient) != 0);
    if (amb_changed && !m->amb_scalable) return 0;
    const unsigned policy = zgx_current_render_policy();
    if (m->render_policy != policy) return 0;
    if (m->needs_lights)
        smbita_gx_sync_live_state(&dc, &tc, 1, shape_fog_off, &fog_t);

    float custom_tm_gl[16];
    const float *tm_override = NULL;
    if (custom_tex_mtx) {
        custom_tm_gl[0]  = custom_tex_mtx[0]; custom_tm_gl[1]  = custom_tex_mtx[4]; custom_tm_gl[2]  = custom_tex_mtx[8];  custom_tm_gl[3]  = 0.0f;
        custom_tm_gl[4]  = custom_tex_mtx[1]; custom_tm_gl[5]  = custom_tex_mtx[5]; custom_tm_gl[6]  = custom_tex_mtx[9];  custom_tm_gl[7]  = 0.0f;
        custom_tm_gl[8]  = custom_tex_mtx[2]; custom_tm_gl[9]  = custom_tex_mtx[6]; custom_tm_gl[10] = custom_tex_mtx[10]; custom_tm_gl[11] = 0.0f;
        custom_tm_gl[12] = custom_tex_mtx[3]; custom_tm_gl[13] = custom_tex_mtx[7]; custom_tm_gl[14] = custom_tex_mtx[11]; custom_tm_gl[15] = 1.0f;
        tm_override = custom_tm_gl;
    }

    flush_batch();
    ensure_scene(0);
    if (!gxm.in_scene) return 0;

    int cur_cull = gxm.cull_mode;
    int cull_dirty = 0;
    const ZeroGxDraw *draws = &zgx.model_pool[m->first_draw];
    const int whale_sample = whale_probe_active();
    for (unsigned idx = 0; idx < m->draw_count; ++idx) {
        const ZeroGxDraw *zd = &draws[idx];
        SceGxmPrimitiveType type;
        unsigned used = 0;
        unsigned icount = gxm_draw_index_count(zd->prim, zd->nverts, &type, &used);
        if (!icount) continue;

        if (gxm.bound_vp != zd->ve->vprog) { sceGxmSetVertexProgram(gxm.ctx, zd->ve->vprog); gxm.bound_vp = zd->ve->vprog; }
        if (gxm.bound_fp != zd->fp) { sceGxmSetFragmentProgram(gxm.ctx, zd->fp); gxm.bound_fp = zd->fp; }

        int want_cull = zd->no_cull ? GX_CULL_NONE : zd->cull_gx;
        if (want_cull != cur_cull) {
            sceGxmSetCullMode(gxm.ctx, zgx_cull_mode(want_cull));
            cur_cull = want_cull;
            cull_dirty = 1;
        }

        void *vb = NULL;
        int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
        if (rc < 0 || !vb) { gxm_fail("ZGX-M ReserveVUB", rc < 0 ? rc : -1); break; }
        zgx_upload_vertex_uniforms(zd->ve, vb, dc, tc, zd, ambient, amb_changed, tm_override, NULL);

        if (zd->frag_bytes) {
            void *fb = NULL;
            rc = sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
            if (rc < 0 || !fb) { gxm_fail("ZGX-M ReserveFUB", rc < 0 ? rc : -1); break; }
            memcpy(fb, zd->frag_blob, zd->frag_bytes);
            if (zd->fe->u_fog) zgx_write_f32(fb, zd->fog_off, zd->fe->u_fog, dc->fog, 4u);
            if (zd->fe->u_fog_color) zgx_write_f32(fb, zd->fog_col_off, zd->fe->u_fog_color, dc->fog_color, 4u);
            ++uniform_fast_uploads;
        }

        for (uint8_t tm = zd->tex_mask; tm; ) {
            int i = __builtin_ctz(tm);
            tm &= (uint8_t)(tm - 1u);
            sceGxmSetFragmentTexture(gxm.ctx, (uint32_t)i, &zd->tex_desc[i]);
            gxm.bound_gxm_tex[i] = NULL;
        }

        sceGxmSetVertexStream(gxm.ctx, 0, zd->vbo);
        const void *indices = (zd->prim == GXD_QUADS) ? gxm.idx_quad.ptr : gxm.idx_linear.ptr;
        rc = sceGxmDraw(gxm.ctx, type, SCE_GXM_INDEX_FORMAT_U16, indices, icount);
        if (rc < 0) { gxm_fail("ZGX-M sceGxmDraw", rc); break; }
        if (whale_sample) whale_probe_draw(zd->ve, zd->fe, dc, NULL, zd->tex, zd->vbo, used);

        gxm.cur_fverts += used;
        ++gxm.prof_static_hits;
        gxm.prof_static_vertices += used;
        ++gxm.prof_static_submits;
        gxm.prof_static_submit_vertices += used;
        ++gxm.draws;
        ++gxm.prof_draws;
    }

    if (cull_dirty) apply_depth_cull();
    ++zgx.model_hits;
    if (m->orig_draw_count > m->draw_count)
        zgx.draws_merged += (unsigned)(m->orig_draw_count - m->draw_count);
    return 1;
}

/* Zero-GX Deformable (Skinned Actor) Fast Path:
 * Reuses cached shader/uniform/texture state for deformable shapes (Aiai) while
 * copying freshly skinned vertices into the dynamic VBO ring in one burst memcpy. */
int smbita_gxm_zgx_deform_has(const void *shape, unsigned expected_draws,
                              const float ambient[3], unsigned light_mask, int light_attn,
                              unsigned avdisp_mode, int shape_fog_off) {
    if (rt_enabled) return 0;
    if (!gxm.ready || !shape || diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (!alpha_audit.captured && alpha_audit.stage_frames == 90 && stage_probe.in_stage1))
        return 0;
    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state || !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t))
        return 0;
    ZeroGxEntry *e = zgx_find(shape, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    if (!e || !e->ready || !e->is_deform || e->draw_count != expected_draws ||
        e->tex_gen != zgx.tex_gen || e->light_mask != light_mask || e->light_attn != light_attn ||
        e->depth_cmp != gxm.depth_cmp || e->depth_func != gxm.depth_func ||
        memcmp(e->acmp, dc->acmp, sizeof e->acmp) != 0)
        return 0;
    if (memcmp(e->ambient, ambient, sizeof e->ambient) != 0 && !e->amb_scalable)
        return 0;
    if (e->render_policy != zgx_current_render_policy())
        return 0;
    return 1;
}

int smbita_gxm_zgx_deform_submit(const void *shape, unsigned draw_idx,
                                 const float *verts, unsigned nverts,
                                 const float ambient[3], unsigned light_mask, int light_attn,
                                 unsigned avdisp_mode, int shape_fog_off, float mat_alpha) {
    if (rt_enabled) return 0;
    if (!gxm.ready || !shape || !verts || mat_alpha != 1.0f ||
        nverts < 3u || nverts > GXM_INDEX_VERTICES || !gxm.dyn_vbo.ptr)
        return 0;
    if (gxm.dyn_vert_pos + nverts > DYN_VERTS_PER_SLOT)
        return 0;
    const GxDrawConsts *dc = NULL;
    const GxTevConsts *tc = NULL;
    uint8_t fog_t = 0;
    if (!&smbita_gx_sync_live_state || !smbita_gx_sync_live_state(&dc, &tc, 0, shape_fog_off, &fog_t))
        return 0;
    ZeroGxEntry *e = zgx_find(shape, gxm.depth_upd, avdisp_mode, fog_t, gxm.blend_key);
    if (!e || !e->ready || !e->is_deform || draw_idx >= e->draw_count ||
        e->draws[draw_idx].nverts != nverts ||
        e->tex_gen != zgx.tex_gen || e->light_mask != light_mask || e->light_attn != light_attn)
        return 0;
    int amb_changed = (memcmp(e->ambient, ambient, sizeof e->ambient) != 0);
    if (amb_changed && !e->amb_scalable) return 0;
    if (e->needs_lights)
        smbita_gx_sync_live_state(&dc, &tc, 1, shape_fog_off, &fog_t);

    flush_batch();
    ensure_scene(0);
    if (!gxm.in_scene) return 0;

    const ZeroGxDraw *zd = &e->draws[draw_idx];
    SceGxmPrimitiveType type;
    unsigned used = 0;
    unsigned icount = gxm_draw_index_count(zd->prim, nverts, &type, &used);
    if (!icount) return 1;

    size_t voff = ((size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.dyn_vert_pos) * 64u;
    void *vdst = (uint8_t *)gxm.dyn_vbo.ptr + voff;
    memcpy(vdst, verts, (size_t)nverts * 64u);
    gxm.dyn_vert_pos += nverts;

    if (gxm.bound_vp != zd->ve->vprog) { sceGxmSetVertexProgram(gxm.ctx, zd->ve->vprog); gxm.bound_vp = zd->ve->vprog; }
    if (gxm.bound_fp != zd->fp) { sceGxmSetFragmentProgram(gxm.ctx, zd->fp); gxm.bound_fp = zd->fp; }

    int want_cull = zd->no_cull ? GX_CULL_NONE : zd->cull_gx;
    int cull_dirty = 0;
    if (want_cull != gxm.cull_mode) {
        sceGxmSetCullMode(gxm.ctx, zgx_cull_mode(want_cull));
        cull_dirty = 1;
    }

    void *vb = NULL;
    int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
    if (rc < 0 || !vb) { gxm_fail("ZGX-D ReserveVUB", rc < 0 ? rc : -1); if (cull_dirty) apply_depth_cull(); return 0; }
    zgx_upload_vertex_uniforms(zd->ve, vb, dc, tc, zd, ambient, amb_changed, NULL, NULL);

    if (zd->frag_bytes) {
        void *fb = NULL;
        rc = sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
        if (rc < 0 || !fb) { gxm_fail("ZGX-D ReserveFUB", rc < 0 ? rc : -1); if (cull_dirty) apply_depth_cull(); return 0; }
        memcpy(fb, zd->frag_blob, zd->frag_bytes);
        if (zd->fe->u_fog) zgx_write_f32(fb, zd->fog_off, zd->fe->u_fog, dc->fog, 4u);
        if (zd->fe->u_fog_color) zgx_write_f32(fb, zd->fog_col_off, zd->fe->u_fog_color, dc->fog_color, 4u);
        ++uniform_fast_uploads;
    }

    for (uint8_t tm = zd->tex_mask; tm; ) {
        int i = __builtin_ctz(tm);
        tm &= (uint8_t)(tm - 1u);
        sceGxmSetFragmentTexture(gxm.ctx, (uint32_t)i, &zd->tex_desc[i]);
        gxm.bound_gxm_tex[i] = NULL;
    }

    sceGxmSetVertexStream(gxm.ctx, 0, vdst);
    const void *indices = (zd->prim == GXD_QUADS) ? gxm.idx_quad.ptr : gxm.idx_linear.ptr;
    rc = sceGxmDraw(gxm.ctx, type, SCE_GXM_INDEX_FORMAT_U16, indices, icount);
    if (cull_dirty) apply_depth_cull();
    if (rc < 0) { gxm_fail("ZGX-D sceGxmDraw", rc); }
    else if (whale_probe_active()) whale_probe_draw(zd->ve, zd->fe, dc, NULL, zd->tex, vdst, used);

    gxm.cur_fverts += used;
    ++gxm.draws;
    ++gxm.prof_draws;
    ++zgx.hits;
    return 1;
}
