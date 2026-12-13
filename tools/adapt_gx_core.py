#!/usr/bin/env python3
"""Forget backend-owned texture handles after native renderer shutdown."""
import argparse
from pathlib import Path

def adapt(source, fixed_gxm=False):
    boundary='    g_gpu->shutdown();'
    if source.count(boundary)!=1:raise ValueError('Review GX shutdown ownership boundary')
    for name in ('s_tr','s_tdq','s_tc','s_th','s_line_scratch'):
        if name not in source:raise ValueError('Review GX cache layout: '+name)
    source='static void smbita_core_forget_resources(void);\nstatic const float* s_dl_ext_verts = NULL;\nstatic void (*s_dl_capture_chunk)(int, int, const float *, unsigned);\nstatic int s_dl_dup_first = 0;\nextern uint64_t g_smbita_prof_gxc_us;\nextern int g_smbita_prof_sample;\n#ifdef __vita__\n#include <psp2/kernel/processmgr.h>\n#endif\n'+source
    source='#ifdef __vita__\nstatic int s_dl_warming;\n#endif\n'+source
    source=source.replace(boundary,boundary+'\n    smbita_core_forget_resources();')
    old_gxc='''    gx_build_matrices(gl);
    s_ui_eff = gx_ui_tev_eff(gl);
    gxfx_build(gl);
    tex_ext_build(gl); /* texgen-src / fog constants */'''
    new_gxc='''#ifdef __vita__
    uint64_t _gxc_t0 = g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
#endif
    gx_build_matrices(gl);
    s_ui_eff = gx_ui_tev_eff(gl);
    gxfx_build(gl);
    tex_ext_build(gl); /* texgen-src / fog constants */
#ifdef __vita__
    if (g_smbita_prof_sample) g_smbita_prof_gxc_us += sceKernelGetSystemTimeWide() - _gxc_t0;
#endif'''
    if old_gxc in source:
        source=source.replace(old_gxc,new_gxc,1)
    # Vita CPU optimization: skip 512B memset + 512B memcmp of tg_post on every
    # draw when no texgen uses GX_TG_NRM (99% of draws in SMB2).
    old_tex_ext='''    memset(post, 0, sizeof(post));
    for (i = 0; i < 8; i++) {
        int k = tex_ptmtx_index(s_tg_post[i]);
        if (s_tg_src[i] != 1 /* GX_TG_NRM */) continue;
        nrmmask |= 1 << i;
        if (s_tg_norm[i]) normmask |= 1 << i;
        if (k >= 0) {
            postmask |= 1 << i;
            mtx34_to_gl(s_ptmtx[k], post[i]);
        } else {
            memset(post[i], 0, sizeof(post[i]));
        }
    }
    s_dc.tg[2] = nrmmask;
    s_dc.tg[3] = normmask;
    s_dc.tg2[0] = postmask;
    if (memcmp(s_tevc.tg_post, post, sizeof(post)) != 0) {
        memcpy(s_tevc.tg_post, post, sizeof(post));
        s_tc_serial++;
    }'''
    new_tex_ext='''    static int s_post_nonzero = 0;
    for (i = 0; i < 8; i++) {
        if (s_tg_src[i] != 1 /* GX_TG_NRM */) continue;
        nrmmask |= 1 << i;
        if (s_tg_norm[i]) normmask |= 1 << i;
        if (tex_ptmtx_index(s_tg_post[i]) >= 0) postmask |= 1 << i;
    }
    s_dc.tg[2] = nrmmask;
    s_dc.tg[3] = normmask;
    s_dc.tg2[0] = postmask;
    if (postmask) {
        memset(post, 0, sizeof(post));
        for (i = 0; i < 8; i++) {
            if (postmask & (1 << i))
                mtx34_to_gl(s_ptmtx[tex_ptmtx_index(s_tg_post[i])], post[i]);
        }
        if (memcmp(s_tevc.tg_post, post, sizeof(post)) != 0) {
            memcpy(s_tevc.tg_post, post, sizeof(post));
            s_tc_serial++;
        }
        s_post_nonzero = 1;
    } else if (s_post_nonzero) {
        memset(s_tevc.tg_post, 0, sizeof(s_tevc.tg_post));
        s_tc_serial++;
        s_post_nonzero = 0;
    }'''
    if old_tex_ext in source:
        source=source.replace(old_tex_ext,new_tex_ext,1)
    # Vita CPU optimization: skip rewriting identity texmtx[0..7] on every draw
    # (~7,000 redundant matrix conversions per frame).
    old_build_mtx='''    for (int i = 0; i < 8; i++) {
        /* GXSetTexCoordGen picks the matrix per coord: GX_TEXMTX0..9 are ids
         * 30,33..57; GX_IDENTITY (60) and anything unrecognized pass through */
        static const Mtx identity = {
            {1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}
        };
        int id = gl->current_tex_coord_gen[i];
        const float (*m)[4] = identity;
        if (id >= 30 && id < 60)
            m = gl->texture_matrices[(id - 30) / 3];
        mtx34_to_gl(m, s_dc.texmtx[i]);
    }'''
    new_build_mtx='''    static const float s_gl_id[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    static unsigned s_texmtx_nonid = 0xFFu;
    for (int i = 0; i < 8; i++) {
        int id = gl->current_tex_coord_gen[i];
        if (id >= 30 && id < 60) {
            mtx34_to_gl(gl->texture_matrices[(id - 30) / 3], s_dc.texmtx[i]);
            s_texmtx_nonid |= (1u << i);
        } else if (s_texmtx_nonid & (1u << i)) {
            memcpy(s_dc.texmtx[i], s_gl_id, sizeof s_gl_id);
            s_texmtx_nonid &= ~(1u << i);
        }
    }'''
    if old_build_mtx in source:
        source=source.replace(old_build_mtx,new_build_mtx,1)
    # Vita CPU optimization: merge consecutive identical-primitive strips/tris/quads
    # inside avdisp display lists so gx_flush_batch() runs once per shape instead of
    # once per ~8-vertex strip (15-20x fewer flushes per frame).
    old_begin_end='''static void core_begin(GxCore* gl, int prim_type, int vtx_fmt, uint16_t count) {
    if (!gl) return;

    gx_flush_batch(gl); /* leftover vertices from a batch missing its GXEnd */
    gl->current_prim_type = prim_type;
    gl->current_vtx_fmt = vtx_fmt;
    gl->batch_has_texcoord = 0;
    (void)count;
}

static void core_end(GxCore* gl) {
    if (!gl) return;
    gx_flush_batch(gl);
}

/* GX streams one vertex at a time, attributes in fixed order with position
 * first, and only the enabled attributes are sent.  So a position write
 * STARTS a vertex (with defaults for the rest) and the other attribute
 * writes update the vertex most recently started. */
static void core_position3f32(GxCore* gl, float x, float y, float z) {
    if (!gl) return;
    if (gl->vertex_count >= MAX_BATCH_VERTS) return;'''
    new_begin_end='''#ifdef __vita__
extern float *smbita_rt_reserve_verts(unsigned) __attribute__((weak));
extern int smbita_rt_extend_verts(const float *, unsigned, unsigned) __attribute__((weak));
static float *s_dl_previous_buffer;
static unsigned s_dl_arena_capacity;

static void smbita_dl_detach_arena(GxCore *gl, int preserve) {
    if (!s_dl_previous_buffer) return;
    if (preserve)
        memcpy(s_dl_previous_buffer, gl->vertex_buffer, (size_t)gl->vertex_count * 64);
    gl->vertex_buffer = s_dl_previous_buffer;
    s_dl_previous_buffer = NULL;
    s_dl_arena_capacity = 0;
}

static void smbita_dl_ensure_arena(GxCore *gl, unsigned needed) {
    if (!s_dl_previous_buffer || needed <= s_dl_arena_capacity) return;
    if (smbita_rt_extend_verts &&
        smbita_rt_extend_verts(gl->vertex_buffer, s_dl_arena_capacity, needed))
        s_dl_arena_capacity = needed;
    else
        smbita_dl_detach_arena(gl, 1);
}

static void smbita_dl_attach_arena(GxCore *gl, unsigned capacity) {
    if (s_dl_warming || !smbita_rt_reserve_verts || s_dl_previous_buffer || gl->vertex_count) return;
    float *slice = smbita_rt_reserve_verts(capacity);
    if (slice) {
        s_dl_previous_buffer = gl->vertex_buffer;
        s_dl_arena_capacity = capacity;
        gl->vertex_buffer = slice;
    }
}
#endif
static int s_dl_batch = 0;
static int s_dl_flushed = 0;
static unsigned s_dl_probe_chunks, s_dl_probe_vertices;
void smbita_gx_dl_probe(unsigned *vertices, unsigned *chunks, int *flushed) {
    GxCore *gl = g_core;
    *vertices = s_dl_probe_vertices + (gl ? gl->vertex_count : 0);
    *chunks = s_dl_probe_chunks + (gl && gl->vertex_count > 0);
    *flushed = s_dl_flushed;
}
void smbita_gx_dl_begin(void) {
    s_dl_capture_chunk = NULL;
    s_dl_dup_first = 0;
    if (g_core && g_core->vertex_count) gx_flush_batch(g_core);
    s_dl_batch = 1;
    s_dl_flushed = 0;
#ifdef __vita__
    s_dl_probe_chunks = s_dl_probe_vertices = 0;
#endif
}
void smbita_gx_dl_watch(void (*capture)(int, int, const float *, unsigned)) {
    s_dl_capture_chunk = capture;
}
int smbita_gx_dl_capture(int* out_prim, int* out_has_tc, const float** out_verts) {
    GxCore* gl = g_core;
    if (!gl || gl->vertex_count <= 0) return 0;
    if (out_prim) *out_prim = gl->current_prim_type;
    if (out_has_tc) *out_has_tc = gl->batch_has_texcoord;
    if (out_verts) *out_verts = gl->vertex_buffer;
    return gl->vertex_count;
}
void smbita_gx_dl_end(void) {
    s_dl_capture_chunk = NULL;
    s_dl_batch = 0;
    s_dl_dup_first = 0;
    if (g_core) gx_flush_batch(g_core);
}
int smbita_gx_dl_replay(int prim, int has_tc, const float* verts, int nverts) {
    GxCore* gl = g_core;
    if (!gl || !verts || nverts <= 0 || nverts > MAX_BATCH_VERTS) return 0;
    gx_flush_batch(gl);
    gl->current_prim_type = prim;
    gl->current_vtx_fmt = 0;
    gl->batch_has_texcoord = has_tc ? 1 : 0;
    float *saved_buffer = gl->vertex_buffer;
    /* Lines, ortho quad UV bounds and tracing also read the GX buffer. */
    gl->vertex_buffer = (float *)verts;
    s_dl_ext_verts = verts;
    gl->vertex_count = nverts;
    gx_flush_batch(gl);
    s_dl_ext_verts = NULL;
    gl->vertex_buffer = saved_buffer;
    return 1;
}
float* smbita_gx_dl_alloc(int count, int has_tc, int* out_dup) {
    GxCore* gl = g_core;
    if (!gl || count <= 0) return NULL;
    int dup = s_dl_dup_first ? 1 : 0;
    if (gl->vertex_count + dup + count > MAX_BATCH_VERTS) return NULL;
#ifdef __vita__
    smbita_dl_ensure_arena(gl, (unsigned)(gl->vertex_count + dup + count));
    if (s_dl_batch) smbita_dl_attach_arena(gl, (unsigned)(count + dup));
#endif
    s_dl_dup_first = 0;
    if (has_tc) gl->batch_has_texcoord = 1;
    int base = gl->vertex_count + dup;
    gl->vertex_count = base + count;
    if (out_dup) *out_dup = dup;
    return &gl->vertex_buffer[base * 16];
}

static void core_begin(GxCore* gl, int prim_type, int vtx_fmt, uint16_t count) {
    if (!gl) return;
    if (gl->vertex_count > 0 && count > 0 &&
        (prim_type & 0xF8) == (gl->current_prim_type & 0xF8)) {
        int p = prim_type & 0xF8;
        if ((p == 0x90 || p == 0x80) && gl->vertex_count + (int)count <= MAX_BATCH_VERTS) {
#ifdef __vita__
            smbita_dl_ensure_arena(gl, (unsigned)gl->vertex_count + count);
#endif
            gl->current_vtx_fmt = vtx_fmt;
            return;
        }
        if (p == 0x98) {
            int extra = (gl->vertex_count & 1) ? 3 : 2;
            if (gl->vertex_count + extra + (int)count <= MAX_BATCH_VERTS) {
#ifdef __vita__
                smbita_dl_ensure_arena(gl, (unsigned)(gl->vertex_count + extra) + count);
#endif
                float* last = &gl->vertex_buffer[(gl->vertex_count - 1) * 16];
                memcpy(&gl->vertex_buffer[gl->vertex_count * 16], last, 16 * sizeof(float));
                gl->vertex_count++;
                if (extra == 3) {
                    memcpy(&gl->vertex_buffer[gl->vertex_count * 16], last, 16 * sizeof(float));
                    gl->vertex_count++;
                }
                s_dl_dup_first = 1;
                gl->current_vtx_fmt = vtx_fmt;
                return;
            }
        }
    }
    s_dl_dup_first = 0;
    if (s_dl_batch && gl->vertex_count > 0) {
        s_dl_flushed = 1;
#ifdef __vita__
        ++s_dl_probe_chunks;
        s_dl_probe_vertices += gl->vertex_count;
#endif
    }
    gx_flush_batch(gl); /* leftover vertices from a batch missing its GXEnd */
    gl->current_prim_type = prim_type;
    gl->current_vtx_fmt = vtx_fmt;
    gl->batch_has_texcoord = 0;
#ifdef __vita__
    if (!s_dl_batch && count >= 64 && count <= MAX_BATCH_VERTS)
        smbita_dl_attach_arena(gl, count);
#endif
    (void)count;
}

static void core_end(GxCore* gl) {
    if (!gl) return;
    int p = gl->current_prim_type & 0xF8;
    if (!s_dl_batch && p != 0x98 && p != 0x90 && p != 0x80) gx_flush_batch(gl);
}

/* GX streams one vertex at a time, attributes in fixed order with position
 * first, and only the enabled attributes are sent.  So a position write
 * STARTS a vertex (with defaults for the rest) and the other attribute
 * writes update the vertex most recently started. */
static void core_position3f32(GxCore* gl, float x, float y, float z) {
    if (!gl) return;
#ifdef __vita__
    smbita_dl_ensure_arena(gl, (unsigned)gl->vertex_count + 1u + s_dl_dup_first);
#endif
    if (s_dl_dup_first) {
        s_dl_dup_first = 0;
        if (gl->vertex_count < MAX_BATCH_VERTS) {
            float* d = &gl->vertex_buffer[gl->vertex_count * 16];
            d[0] = x;    d[1] = y;    d[2] = z;
            d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
            d[6] = 1.0f; d[7] = 1.0f; d[8] = 1.0f; d[9] = 1.0f;
            d[10] = -1.0f; d[11] = -1.0f;
            d[12] = d[13] = d[14] = d[15] = 0.0f;
            gl->vertex_count++;
        }
    }
    if (gl->vertex_count >= MAX_BATCH_VERTS) return;'''
    if old_begin_end not in source:
        raise ValueError('Review GX core_begin/core_end layout')
    source=source.replace(old_begin_end,new_begin_end,1)
    first = 'static void gx_flush_batch_impl(GxCore* gl);'
    source = source.replace(first, '#ifdef __vita__\nstatic void smbita_dl_detach_arena(GxCore *, int);\n#endif\n' + first, 1)
    first = 'static void gx_flush_batch(GxCore* gl) {\n    if (gl->vertex_count == 0) return;'
    if source.count(first) != 1:
        raise ValueError('Review GX display-list capture boundary')
    source = source.replace(first, first + '''
#ifdef __vita__
    const uint64_t hud_start = smbita_hud_probe_clock();
#endif
    if (s_dl_capture_chunk)
        s_dl_capture_chunk(gl->current_prim_type, gl->batch_has_texcoord,
                           gl->vertex_buffer, (unsigned)gl->vertex_count);''', 1)
    source = source.replace('static void gx_flush_batch(GxCore* gl) {', '''#ifdef __vita__
static void gx_flush_batch(GxCore *gl);
static int s_dl_saved_prim, s_dl_saved_format, s_dl_saved_texcoord;
void smbita_gx_dl_warm(int active) {
    GxCore *gl = g_core;
    if (!gl) return;
    if (active) {
        gx_flush_batch(gl);
        s_dl_saved_prim = gl->current_prim_type;
        s_dl_saved_format = gl->current_vtx_fmt;
        s_dl_saved_texcoord = gl->batch_has_texcoord;
    } else {
        gl->current_prim_type = s_dl_saved_prim;
        gl->current_vtx_fmt = s_dl_saved_format;
        gl->batch_has_texcoord = s_dl_saved_texcoord;
    }
    s_dl_warming = active;
}
#endif

static void gx_flush_batch(GxCore* gl) {''', 1)
    marker = 'gl->vertex_buffer, (unsigned)gl->vertex_count);'
    source = source.replace(marker, marker + '''
#ifdef __vita__
    if (s_dl_warming) {
        gl->vertex_count = 0;
        gl->batch_has_texcoord = 0;
        smbita_dl_detach_arena(gl, 0);
        return;
    }
#endif''', 1)
    first = '        gx_flush_batch_impl(gl);\n    }\n}'
    if source.count(first) != 1:
        raise ValueError('Review GX batch arena lifetime')
    source = source.replace(first, first[:-1] + '''#ifdef __vita__
    smbita_dl_detach_arena(gl, 0);
    if (hud_start) smbita_hud_probe_note(HUD_GX_FLUSH, hud_start);
#endif
}''', 1)
    # Vita CPU optimization: zero-copy replay of cached display-list vertices
    # (avoids copying ~2.3 MB/frame into gl->vertex_buffer before g_gpu->draw).
    old_replay_verts='''        d.prim = gx_prim_class(gl->current_prim_type);
        d.verts = gl->vertex_buffer;
        d.nverts = gl->vertex_count;'''
    new_replay_verts='''        s_dl_dup_first = 0;
        d.prim = gx_prim_class(gl->current_prim_type);
        d.verts = s_dl_ext_verts ? s_dl_ext_verts : gl->vertex_buffer;
        d.nverts = gl->vertex_count;'''
    if old_replay_verts in source:
        source=source.replace(old_replay_verts,new_replay_verts,1)
    # Vita CPU optimization: in gxfx_build(), only convert enabled lights and
    # active TEV stages (0..n-1) instead of all 8 lights + all 8 stages every time.
    old_gxfx_body='''    for (i = 0; i < 8; i++) {
        const GxfxLight* L = &s_gx.lights[i];
        int j;
        for (j = 0; j < 3; j++) {
            s_tevc.lpos[i][j] = L->pos[j];
            s_tevc.ldir[i][j] = L->dir[j];
            s_tevc.lcos[i][j] = L->a[j];
            s_tevc.ldist[i][j] = L->k[j];
        }
        s_tevc.lpos[i][3] = s_tevc.ldir[i][3] = s_tevc.lcos[i][3] = s_tevc.ldist[i][3] = 0.0f;
        for (j = 0; j < 4; j++) s_tevc.lcol[i][j] = L->color[j] / 255.0f;
    }
    {
        int n = s_gx.n_stages < 1 ? 1 : (s_gx.n_stages > 8 ? 8 : s_gx.n_stages);
        for (i = 0; i < 8; i++) {
            s_tevc.ord[i][0] = s_gx.ord[i][0];
            s_tevc.ord[i][1] = s_gx.ord[i][1];
            s_tevc.ord[i][2] = s_gx.ord[i][2];
            s_tevc.ord[i][3] = gxfx_swap_bits(i);
            gxfx_konst(i, s_tevc.konst[i]);
        }
        s_tevc.misc[0] = n;
        memcpy(s_tevc.cin, s_gx.cin, sizeof(s_tevc.cin));
        memcpy(s_tevc.ain, s_gx.ain, sizeof(s_tevc.ain));
        memcpy(s_tevc.cop, s_gx.cop, sizeof(s_tevc.cop));
        memcpy(s_tevc.aop, s_gx.aop, sizeof(s_tevc.aop));
        memcpy(s_tevc.reg, s_gx.reg, sizeof(s_tevc.reg));
    }'''
    new_gxfx_body='''    {
        const unsigned lmask = (s_gx.chan_enable[0] ? (unsigned)s_gx.chan_mask[0] : 0u) |
                               (s_gx.chan_enable[1] ? (unsigned)s_gx.chan_mask[1] : 0u);
        if (lmask) {
            const float inv255 = 1.0f / 255.0f;
            for (i = 0; i < 8; i++) {
                if (!(lmask & (1u << i))) continue;
                const GxfxLight* L = &s_gx.lights[i];
                s_tevc.lpos[i][0] = L->pos[0]; s_tevc.lpos[i][1] = L->pos[1]; s_tevc.lpos[i][2] = L->pos[2]; s_tevc.lpos[i][3] = 0.0f;
                s_tevc.ldir[i][0] = L->dir[0]; s_tevc.ldir[i][1] = L->dir[1]; s_tevc.ldir[i][2] = L->dir[2]; s_tevc.ldir[i][3] = 0.0f;
                s_tevc.lcos[i][0] = L->a[0]; s_tevc.lcos[i][1] = L->a[1]; s_tevc.lcos[i][2] = L->a[2]; s_tevc.lcos[i][3] = 0.0f;
                s_tevc.ldist[i][0] = L->k[0]; s_tevc.ldist[i][1] = L->k[1]; s_tevc.ldist[i][2] = L->k[2]; s_tevc.ldist[i][3] = 0.0f;
                s_tevc.lcol[i][0] = L->color[0] * inv255; s_tevc.lcol[i][1] = L->color[1] * inv255;
                s_tevc.lcol[i][2] = L->color[2] * inv255; s_tevc.lcol[i][3] = L->color[3] * inv255;
            }
        }
    }
    {
        int n = s_gx.n_stages < 1 ? 1 : (s_gx.n_stages > 8 ? 8 : s_gx.n_stages);
        for (i = 0; i < n; i++) {
            s_tevc.ord[i][0] = s_gx.ord[i][0];
            s_tevc.ord[i][1] = s_gx.ord[i][1];
            s_tevc.ord[i][2] = s_gx.ord[i][2];
            s_tevc.ord[i][3] = gxfx_swap_bits(i);
            gxfx_konst(i, s_tevc.konst[i]);
        }
        s_tevc.misc[0] = n;
        memcpy(s_tevc.cin, s_gx.cin, (size_t)n * sizeof(s_tevc.cin[0]));
        memcpy(s_tevc.ain, s_gx.ain, (size_t)n * sizeof(s_tevc.ain[0]));
        memcpy(s_tevc.cop, s_gx.cop, (size_t)n * sizeof(s_tevc.cop[0]));
        memcpy(s_tevc.aop, s_gx.aop, (size_t)n * sizeof(s_tevc.aop[0]));
        memcpy(s_tevc.reg, s_gx.reg, sizeof(s_tevc.reg));
    }'''
    if old_gxfx_body in source:
        source=source.replace(old_gxfx_body,new_gxfx_body,1)
    from adapt_gx_state_guards import adapt as adapt_state_guards
    source = adapt_state_guards(source)
    from adapt_native_materials import adapt_core
    source = adapt_core(source)
    from adapt_draw_reuse import adapt as adapt_draw_reuse
    source = adapt_draw_reuse(source)
    from adapt_shared_uniforms import adapt as adapt_shared_uniforms
    source = adapt_shared_uniforms(source)
    from adapt_minimap_depth import adapt_core as adapt_minimap_depth_core
    source = adapt_minimap_depth_core(source)
    from adapt_efb_fallback import adapt as adapt_efb_fallback
    source = adapt_efb_fallback(source)
    from adapt_blank_copy_cache import adapt as adapt_blank_copy_cache, REPEAT_EFFECT
    source = adapt_blank_copy_cache(source)
    from adapt_ui_constants import adapt as adapt_ui_constants
    source = adapt_ui_constants(source)
    from adapt_dynamic_stream import adapt as adapt_dynamic_stream
    source = adapt_dynamic_stream(source)
    from adapt_prepared_textures import adapt as adapt_prepared
    source = adapt_prepared(source)
    from adapt_scene_packets import adapt_core as adapt_scene_packets
    source = adapt_scene_packets(source)
    from adapt_degenerate_gx import adapt_core as adapt_lava_embers
    source = adapt_lava_embers(source)
    tex_destroy_loop = '''    if (!s_ntdq) return;
    gx_flush_pending(gl);
    for (i = 0; i < s_ntdq; i++) {
        void* h = s_tdq[i];
        for (s = 0; s < 8; s++) if (gl->bound_textures[s] == h) break;
        if (s < 8) { s_tdq[n++] = h; continue; }   /* still bound: keep */
        g_gpu->tex_destroy(h);
        g_tex_destroyed++;
    }
    s_ntdq = n;'''
    if source.count(tex_destroy_loop) == 1:
        source = source.replace(tex_destroy_loop, '''    if (!s_ntdq) return;
    gx_flush_pending(gl);
    extern void smbita_gxm_texture_batch_begin(void) __attribute__((weak));
    extern void smbita_gxm_texture_batch_end(void) __attribute__((weak));
    const int batch_destroy = s_ntdq > 1 && smbita_gxm_texture_batch_begin && smbita_gxm_texture_batch_end;
    if (batch_destroy) smbita_gxm_texture_batch_begin();
    for (i = 0; i < s_ntdq; i++) {
        void* h = s_tdq[i];
        for (s = 0; s < 8; s++) if (gl->bound_textures[s] == h) break;
        if (s < 8) { s_tdq[n++] = h; continue; }   /* still bound: keep */
        g_gpu->tex_destroy(h);
        g_tex_destroyed++;
    }
    if (batch_destroy) smbita_gxm_texture_batch_end();
    s_ntdq = n;''', 1)
    # The Vita Main Game links gx_hfr_60, whose selected backend is always
    # the one given to hfr_init. Give the linker a constant dispatch table.
    if fixed_gxm:
        source = source.replace('g_gpu->', 'gx_gpu_gl.')
        REPEAT_EFFECT = REPEAT_EFFECT.replace('g_gpu->', 'gx_gpu_gl.')
    from adapt_ui_vertices import CORE as ui_quad_core
    from adapt_particles import CORE as particle_core
    return source+ui_quad_core+particle_core+'''
uint32_t *smbita_decode_boot_cmpr(const void *pixels, int width, int height) {
    return gx_decode_texture(pixels, width, height, GX_TF_CMPR);
}

/* Native backend shutdown has finished the GPU and destroyed every texture
 * it created, including retired and EFB-copy handles. Forget CPU identities
 * after that ownership boundary; never dereference/destroy stale GPU handles. */
static void smbita_core_forget_resources(void) {
    s_smbita_matrices.valid=0;
    s_smbita_shader_structure_dirty=1;
    free(s_tr);s_tr=NULL;s_ntr=s_ctr=0;
    s_tr_free_head=s_tr_free_tail=-1;s_tr_nfree=0;
    memset(s_th,0,sizeof s_th);
    free(s_tdq);s_tdq=NULL;s_ntdq=s_ctdq=0;
    memset(s_tc,0,sizeof s_tc);s_tc_npending=0;s_tc_stamp=0;
    s_nfreed=s_freed_all=0;s_tex_frame=0;
    free(s_line_scratch);s_line_scratch=NULL;
    s_copy_clear_rgba=0x000000FF;s_copy_clear_z=1.0f;
    s_cp_l=s_cp_t=0;s_cp_w=s_cp_dw=640;s_cp_h=s_cp_dh=480;s_cp_fmt=4;
    s_gc_fb_h=480.0f;g_gx_presents_frames=0;
}
''' + REPEAT_EFFECT

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('source',type=Path);ap.add_argument('output',type=Path)
    ap.add_argument('--fixed-gxm', action='store_true')
    args=ap.parse_args();result=adapt(args.source.read_text(), args.fixed_gxm);args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_text(result)
