#include "gx_cg_gen.h"
#include "vita_config.h"
#include "vita_load_prof.h"
#include <vitashark.h>
#include <psp2/io/stat.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *p;
    size_t len;
    size_t cap;
    int overflow;
} SB;

static void sb_add(SB *s, const char *fmt, ...) {
    if (s->overflow) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s->p + s->len, s->cap - s->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= s->cap - s->len) { s->overflow = 1; return; }
    s->len += (size_t)n;
}

uint64_t smbita_cg_hash_bytes(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void smbita_cg_canonical_frag_key(GxFragKey *k) {
    /* Only remove sampler-valid bits the source generator never reads. */
    if(!k->gx_mode || k->ui_tev) {k->tex_valid=0;return;}
    unsigned used=0;
    for(unsigned i=0;i<k->tev_n && i<8;++i)
        if(k->st[i].ord_map>=0 && k->st[i].ord_map<8) used|=1u<<k->st[i].ord_map;
    if (!k->ind_on && k->iord[0][0] >= 2 && k->iord[0][0] <= 7)
        used |= (2u << k->iord[0][0]) - 2u;
    if(k->ind_on) for(unsigned i=0;i<k->ind_n && i<4;++i)
        if(k->iord[i][1]<8) used|=1u<<k->iord[i][1];
    k->tex_valid&=(uint8_t)used;
}

uint8_t smbita_cg_make_frag_key(const GxDrawCall *d, GxFragKey *out) {
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    memset(out, 0, sizeof *out);
    out->gx_mode = (uint8_t)(c->mode[0] != 0);
    out->ui_tev = (uint8_t)(c->mode[1] != 0);
    out->has_tex = (uint8_t)(c->mode[2] != 0);
    out->uvclamp = (uint8_t)(c->mode[3] != 0 && d->rects != NULL);
    out->fog_type = (c->fog[0] >= 0.5f) ? (uint8_t)(((int)(c->fog[0] + 0.5f)) & 7) : 0;
    if (c->fog[0] >= 0.5f && out->fog_type == 0) out->fog_type = 2; /* linear fallback */
    out->acmp0 = (uint8_t)(c->acmp[0] & 7);
    out->acmp1 = (uint8_t)(c->acmp[1] & 7);
    out->acmp_op = (uint8_t)(c->acmp[2] & 3);
    out->tex_valid = (uint8_t)(c->tg2[1] & 0xFF);

    uint8_t tc_mask = 0;
    if (!out->gx_mode || out->ui_tev) {
        if (out->has_tex) tc_mask |= 1u;
        if (!out->gx_mode && !out->ui_tev && out->has_tex && c->tg2[3] == SMBITA_DRAW_ATLAS_ADDRESSING)
            out->iord[0][0] = 1;
        out->tex_valid=0;
        return tc_mask;
    }

    int n = t->misc[0];
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    out->tev_n = (uint8_t)n;
    out->ind_on = (uint8_t)(t->misc[1] & 0xFF);
    out->ind_n = out->ind_on ? (uint8_t)(t->misc[2] > 4 ? 4 : (t->misc[2] < 0 ? 0 : t->misc[2])) : 0;
    if (out->ind_on) {
        for (int i = 0; i < out->ind_n; ++i) {
            for (int j = 0; j < 4; ++j) out->iord[i][j] = (uint8_t)(t->iord[i][j] & 0xFF);
            if (t->iord[i][0] >= 0 && t->iord[i][0] < 8) tc_mask |= (uint8_t)(1u << t->iord[i][0]);
        }
    }
    for (int s = 0; s < n; ++s) {
        GxFragStageKey *sk = &out->st[s];
        sk->ord_tc = (int8_t)t->ord[s][0];
        sk->ord_map = (int8_t)t->ord[s][1];
        sk->ord_ras = (uint8_t)(t->ord[s][2] != 0);
        sk->ord_swap = (uint16_t)(t->ord[s][3] & 0xFFFF);
        if (sk->ord_map >= 0 && sk->ord_map < 8 && (out->tex_valid & (1u << sk->ord_map)) &&
            sk->ord_tc >= 0 && sk->ord_tc < 8)
            tc_mask |= (uint8_t)(1u << sk->ord_tc);
        for (int j = 0; j < 4; ++j) {
            sk->cin[j] = (uint8_t)(t->cin[s][j] & 0xF);
            sk->ain[j] = (uint8_t)(t->ain[s][j] & 0x7);
            sk->cop[j] = (uint8_t)(t->cop[s][j] & 0xFF);
            sk->aop[j] = (uint8_t)(t->aop[s][j] & 0xFF);
            if (out->ind_on) sk->tind[j] = (uint8_t)(t->tind[s][j] & 0xFF);
        }
    }
    uint8_t posm = (uint8_t)(c->tg[0] & tc_mask);
    uint8_t nrmm = (uint8_t)(c->tg[2] & tc_mask);
    uint8_t postm = (uint8_t)(c->tg2[0] & nrmm);
    uint8_t q1m = (uint8_t)(c->tg2[2] & (posm | nrmm));
    out->tc_proj_mask = (uint8_t)(((posm | nrmm) & (uint8_t)(~q1m | postm)) & tc_mask);
    smbita_cg_canonical_frag_key(out);
    return tc_mask;
}

void smbita_cg_make_vert_key(const GxDrawCall *d, uint8_t tc_mask, GxVertKey *out) {
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    memset(out, 0, sizeof *out);
    out->gx_mode = (uint8_t)(c->mode[0] != 0 && c->mode[1] == 0);
    out->tc_mask = tc_mask;
    out->fog_on = (uint8_t)(c->fog[0] >= 0.5f);
    /* Use the measured default-buffer shader ABI. Shared slots are withdrawn
     * after the physical system crash; never request their cached programs. */
    out->depth_clamp = SMBITA_VERTEX_CLIP_VERSION | (d->depth_clamp!=0);
    out->has_uvrect = (uint8_t)(c->mode[3] != 0 && d->rects != NULL);
    if (!out->gx_mode) {
        out->tg_posmask = (uint8_t)(c->tg[0] & 1);
        out->tg_nrmmask = (uint8_t)(c->tg[2] & 1);
        if (!c->mode[1] && (tc_mask & 1u) && c->tg2[3] == SMBITA_DRAW_ATLAS_ADDRESSING)
            out->depth_clamp |= SMBITA_VERTEX_ATLAS;
        return;
    }
    uint8_t cf = 0;
    if (t->chan[0][0]) cf |= 1u;
    if (t->chan[1][0]) cf |= 2u;
    if (t->chan[0][1]) cf |= 4u;
    if (t->chan[1][1]) cf |= 8u;
    if (t->chan[0][2]) cf |= 16u;
    if (t->chan[1][2]) cf |= 32u;
    out->chan_flags = cf;
    out->light_mask0 = (t->chan[0][0]) ? (uint8_t)(t->chan[0][3] & 0xFF) : 0;
    out->light_mask1 = (t->chan[1][0]) ? (uint8_t)(t->chan[1][3] & 0xFF) : 0;
    out->chan0_fn = (uint8_t)((t->chanfn[0][0] & 3) | ((t->chanfn[0][1] & 3) << 2));
    out->chan1_fn = (uint8_t)((t->chanfn[1][0] & 3) | ((t->chanfn[1][1] & 3) << 2));
    out->tg_posmask = (uint8_t)(c->tg[0] & tc_mask);
    out->tg_nrmmask = (uint8_t)(c->tg[2] & tc_mask);
    out->tg_normmask = (uint8_t)(c->tg[3] & out->tg_nrmmask);
    out->tg_postmask = (uint8_t)(c->tg2[0] & out->tg_nrmmask);
    out->tg_q1mask = (uint8_t)(c->tg2[2] & (out->tg_posmask | out->tg_nrmmask));
    out->tc_proj_mask = (uint8_t)(((out->tg_posmask | out->tg_nrmmask) & (uint8_t)(~out->tg_q1mask | out->tg_postmask)) & tc_mask);
    /* Only keep tg_srcsel bits for active non-pos/non-nrm texcoords. */
    uint16_t srcsel = 0;
    for (int i = 0; i < 8; ++i) {
        if ((tc_mask & (1u << i)) && !((out->tg_posmask | out->tg_nrmmask) & (1u << i))) {
            srcsel |= (uint16_t)(((c->tg[1] >> (2 * i)) & 3) << (2 * i));
        }
    }
    out->tg_srcsel = srcsel;
}

void smbita_cg_make_particle_vert_key(const GxVertKey *input,GxVertKey *out) {
    GxVertKey source=*input;memset(out,0,sizeof *out);
    out->gx_mode=1;out->chan_flags=12;out->tc_mask=source.tc_mask;
    out->tc_proj_mask=source.tc_proj_mask;out->fog_on=source.fog_on;
    out->depth_clamp=source.depth_clamp|SMBITA_VERTEX_PARTICLE;
}

static void emit_chan_light_cg(SB *s, int ch, uint8_t lmask, uint8_t fn, int matsrc, int ambsrc) {
    int diff_fn = fn & 3;
    int attn_fn = (fn >> 2) & 3;
    sb_add(s, "  float4 mat%d = %s;\n", ch, matsrc ? "a_col" : "u_mat");
    sb_add(s, "  float4 acc%d = %s;\n", ch, ambsrc ? "a_col" : "u_amb");
    for (int i = 0; i < 8; ++i) {
        if (!(lmask & (1u << i))) continue;
        sb_add(s, "  {\n");
        sb_add(s, "    float3 L = u_lpos[%d].xyz - pos.xyz;\n", i);
        sb_add(s, "    float d2 = dot(L, L); float d = sqrt(d2); L /= max(d, 1e-6f);\n");
        sb_add(s, "    float nl = dot(L, N);\n");
        if (diff_fn == 0) sb_add(s, "    float diff = 1.0f;\n");
        else if (diff_fn == 1) sb_add(s, "    float diff = nl;\n");
        else sb_add(s, "    float diff = max(nl, 0.0f);\n");
        if (attn_fn == 1) {
            sb_add(s, "    float cs = max(0.0f, dot(L, u_ldir[%d].xyz));\n", i);
            sb_add(s, "    float3 a = u_lcos[%d].xyz; float3 k = u_ldist[%d].xyz;\n", i, i);
            sb_add(s, "    float attn = max(0.0f, a.x + a.y * cs + a.z * cs * cs) / max(dot(k, float3(1.0f, d, d2)), 1e-6f);\n");
            sb_add(s, "    acc%d += diff * attn * u_lcol[%d];\n", ch, i);
        } else if (attn_fn == 0) {
            sb_add(s, "    float cs = (nl >= 0.0f) ? max(0.0f, dot(N, u_ldir[%d].xyz)) : 0.0f;\n", i);
            sb_add(s, "    float3 a = u_lcos[%d].xyz; float3 k = u_ldist[%d].xyz;\n", i, i);
            sb_add(s, "    float attn = max(0.0f, a.x + a.y * cs + a.z * cs * cs) / max(k.x + k.y * cs + k.z * cs * cs, 1e-6f);\n");
            sb_add(s, "    acc%d += diff * attn * u_lcol[%d];\n", ch, i);
        } else {
            sb_add(s, "    acc%d += diff * u_lcol[%d];\n", ch, i);
        }
        sb_add(s, "  }\n");
    }
    sb_add(s, "  float4 ch%d = mat%d * saturate(acc%d);\n", ch, ch, ch);
}

size_t smbita_cg_gen_vert(const GxVertKey *k, char *buf, size_t cap) {
    SB s = { buf, 0, cap, 0 };
    const int particle=(k->depth_clamp & SMBITA_VERTEX_PARTICLE)!=0;
    const int platform=(k->depth_clamp & SMBITA_VERTEX_PLATFORM)!=0;
    const int need_nrm = !particle && k->gx_mode && ((k->chan_flags & 3) != 0 || k->tg_nrmmask != 0);
    const int need_lights = !particle && k->gx_mode && ((k->light_mask0 | k->light_mask1) != 0);

    if(k->depth_clamp & SMBITA_VERTEX_SHARED)
        sb_add(&s,"struct SmbitaVertexFrame { float4x4 u_proj; float4 u_lpos[8]; float4 u_ldir[8]; float4 u_lcos[8]; float4 u_ldist[8]; float4 u_lcol[8]; };\n"
            "uniform SmbitaVertexFrame smbita_vertex_frame : BUFFER[1];\n"
            "#define u_proj smbita_vertex_frame.u_proj\n#define u_lpos smbita_vertex_frame.u_lpos\n"
            "#define u_ldir smbita_vertex_frame.u_ldir\n#define u_lcos smbita_vertex_frame.u_lcos\n"
            "#define u_ldist smbita_vertex_frame.u_ldist\n#define u_lcol smbita_vertex_frame.u_lcol\n");
    sb_add(&s, "void main(\n");
    sb_add(&s, "  float3 a_pos,\n");
    if (need_nrm) sb_add(&s, "  float3 a_nrm,\n");
    sb_add(&s, "  float4 a_col,\n");
    if(particle) for(unsigned i=0;i<3;++i) {
        if(k->tc_mask & (1u<<i)) sb_add(&s,"  float3 a_ptc%d,\n",i);
    }
    if(!particle) sb_add(&s, "  float2 a_tc0,\n");
    const int atlas = !!(k->depth_clamp & SMBITA_VERTEX_ATLAS);
    const int material = !!(k->depth_clamp & SMBITA_VERTEX_MATERIAL);
    if (!particle && (k->gx_mode || atlas)) {
        sb_add(&s, "  float2 a_tc1,\n");
        sb_add(&s, "  float2 a_tc2,\n");
    }
    if (k->has_uvrect) sb_add(&s, "  float4 a_uvrect,\n");
    if (platform) sb_add(&s, "  float a_platform,\n");
    if(!(k->depth_clamp & SMBITA_VERTEX_SHARED)) sb_add(&s, "  uniform float4x4 u_proj,\n");
    sb_add(&s, "  uniform float4x4 u_mv,\n");
    if (k->gx_mode && (k->chan_flags & 3) != 0) sb_add(&s, "  uniform float4x4 u_nrm,\n");
    if (platform) for (int i = 1; i < SMBITA_PLATFORM_PARTS; ++i) {
        sb_add(&s, "  uniform float4x4 u_mv%d,\n", i);
        if (k->chan_flags & 3) sb_add(&s, "  uniform float4x4 u_nrm%d,\n", i);
    }
    for (int i = 0; !particle && i < 8; ++i) {
        if (k->tc_mask & (1u << i)) sb_add(&s, "  uniform float4x4 u_texmtx%d,\n", i);
    }
    for (int i = 0; !particle && i < 8; ++i) {
        if (k->tg_postmask & (1u << i)) sb_add(&s, "  uniform float4x4 u_post%d,\n", i);
    }
    if (k->gx_mode) {
        if ((k->chan_flags & 4) == 0 || (k->chan_flags & 8) == 0) sb_add(&s, "  uniform float4 u_mat,\n");
        if ((k->chan_flags & 3) != 0) sb_add(&s, "  uniform float4 u_amb,\n");
        if (need_lights && !(k->depth_clamp & SMBITA_VERTEX_SHARED)) {
            sb_add(&s, "  uniform float4 u_lpos[8],\n");
            sb_add(&s, "  uniform float4 u_ldir[8],\n");
            sb_add(&s, "  uniform float4 u_lcos[8],\n");
            sb_add(&s, "  uniform float4 u_ldist[8],\n");
            sb_add(&s, "  uniform float4 u_lcol[8],\n");
        }
    }
    sb_add(&s, "  out float4 o_pos : POSITION,\n");
    sb_add(&s, "  out float4 o_col : COLOR0");
    int tslot = 0;
    for (int i = 0; i < 8; ++i) {
        if (k->tc_mask & (1u << i)) {
            if (k->tc_proj_mask & (1u << i))
                sb_add(&s, ",\n  out float3 o_tc%d : TEXCOORD%d", i, tslot++);
            else
                sb_add(&s, ",\n  out float2 o_tc%d : TEXCOORD%d", i, tslot++);
        }
    }
    if (k->fog_on) sb_add(&s, ",\n  out float o_eyez : TEXCOORD%d", tslot++);
    if (atlas) sb_add(&s, ",\n  out float4 o_atlas : TEXCOORD%d", tslot++);
    if (material) sb_add(&s, ",\n  out float o_material : TEXCOORD%d", tslot++);
    if (k->has_uvrect) sb_add(&s, ",\n  out float4 o_uvrect : TEXCOORD%d", tslot++);
    sb_add(&s, "\n) {\n");

    if (platform) {
        sb_add(&s, "  float4x4 mv = u_mv;\n");
        if (k->chan_flags & 3) sb_add(&s, "  float4x4 nrm = u_nrm;\n");
        for (int i = 1; i < SMBITA_PLATFORM_PARTS; ++i) {
            sb_add(&s, "  %sif (a_platform > %.1ff) { mv = u_mv%d;",
                   i > 1 ? "else " : "", SMBITA_PLATFORM_PARTS - i - 0.5, SMBITA_PLATFORM_PARTS - i);
            if (k->chan_flags & 3) sb_add(&s, " nrm = u_nrm%d;", SMBITA_PLATFORM_PARTS - i);
            sb_add(&s, " }\n");
        }
    }
    sb_add(&s, "  float4 pos = mul(float4(a_pos, 1.0f), %s);\n", platform ? "mv" : "u_mv");
    sb_add(&s, "  float4 clip = mul(pos, u_proj);\n");
    sb_add(&s, "  clip.z = clip.z + clip.w;\n");
    if(k->depth_clamp & 1u)
        sb_add(&s, "  if (clip.w > 0.0f) clip.z = clamp(clip.z, 0.0f, clip.w * 0.99999f);\n");
    sb_add(&s, "  o_pos = clip;\n");
    if (k->fog_on) sb_add(&s, "  o_eyez = -pos.z;\n");
    if (material) sb_add(&s, "  o_material = a_tc1.x;\n");
    if(particle) {
        sb_add(&s,"  o_col = a_col;\n");
        for(unsigned i=0;i<3;++i)if(k->tc_mask & (1u<<i))
            sb_add(&s,"  o_tc%d = a_ptc%d.%s;\n",i,i,(k->tc_proj_mask&(1u<<i))?"xyz":"xy");
        sb_add(&s,"}\n");return s.overflow?0:s.len;
    }
    if (k->has_uvrect) {
        if ((k->tc_mask & 1u) && !(k->tg_posmask & 1u) && !(k->tg_nrmmask & 1u)) {
            sb_add(&s, "  { float2 r0 = mul(float4(a_uvrect.xy, 0.0f, 1.0f), u_texmtx0).xy;\n");
            sb_add(&s, "    float2 r1 = mul(float4(a_uvrect.zy, 0.0f, 1.0f), u_texmtx0).xy;\n");
            sb_add(&s, "    float2 r2 = mul(float4(a_uvrect.xw, 0.0f, 1.0f), u_texmtx0).xy;\n");
            sb_add(&s, "    float2 r3 = mul(float4(a_uvrect.zw, 0.0f, 1.0f), u_texmtx0).xy;\n");
            sb_add(&s, "    o_uvrect = float4(min(min(r0, r1), min(r2, r3)), max(max(r0, r1), max(r2, r3))); }\n");
        } else {
            sb_add(&s, "  o_uvrect = float4(-1e30f, -1e30f, 1e30f, 1e30f);\n");
        }
    }

    if (!k->gx_mode) {
        sb_add(&s, "  o_col = a_col;\n");
        if (atlas) sb_add(&s, "  o_atlas = float4(a_tc1, a_tc2);\n");
        if (k->tc_mask & 1u) {
            if (atlas || k->tg_posmask || k->tg_nrmmask)
                sb_add(&s, "  o_tc0 = a_tc0;\n");
            else
                sb_add(&s, "  o_tc0 = mul(float4(a_tc0, 0.0f, 1.0f), u_texmtx0).xy;\n");
        }
        sb_add(&s, "}\n");
        return s.overflow ? 0 : s.len;
    }

    if ((k->chan_flags & 3) == 0) {
        sb_add(&s, "  float4 c0 = %s;\n", (k->chan_flags & 4) ? "a_col" : "u_mat");
        sb_add(&s, "  float a1 = %s.a;\n", (k->chan_flags & 8) ? "a_col" : "u_mat");
        sb_add(&s, "  o_col = float4(c0.rgb, a1);\n");
    } else {
        sb_add(&s, "  float3 N = mul(float4(a_nrm, 0.0f), %s).xyz;\n", platform ? "nrm" : "u_nrm");
        sb_add(&s, "  float n2 = dot(N, N); N = (n2 > 0.0f) ? (N * rsqrt(n2)) : float3(0.0f, 0.0f, 1.0f);\n");
        if (k->chan_flags & 1)
            emit_chan_light_cg(&s, 0, k->light_mask0, k->chan0_fn, (k->chan_flags & 4) != 0, (k->chan_flags & 16) != 0);
        else
            sb_add(&s, "  float4 ch0 = %s;\n", (k->chan_flags & 4) ? "a_col" : "u_mat");
        if (k->chan_flags & 2)
            emit_chan_light_cg(&s, 1, k->light_mask1, k->chan1_fn, (k->chan_flags & 8) != 0, (k->chan_flags & 32) != 0);
        else
            sb_add(&s, "  float4 ch1 = %s;\n", (k->chan_flags & 8) ? "a_col" : "u_mat");
        sb_add(&s, "  o_col = float4(ch0.rgb, ch1.a);\n");
    }

    for (int i = 0; i < 8; ++i) {
        if (!(k->tc_mask & (1u << i))) continue;
        int is_proj = (k->tc_proj_mask & (1u << i)) != 0;
        if (k->tg_posmask & (1u << i)) {
            sb_add(&s, "  { float3 t = mul(float4(a_pos, 1.0f), u_texmtx%d).xyz;\n", i);
            if (k->tg_q1mask & (1u << i)) sb_add(&s, "    t.z = 1.0f;\n");
            sb_add(&s, is_proj ? "    o_tc%d = t; }\n" : "    o_tc%d = t.xy; }\n", i);
        } else if (k->tg_nrmmask & (1u << i)) {
            sb_add(&s, "  { float3 t = mul(float4(a_nrm, 1.0f), u_texmtx%d).xyz;\n", i);
            if (k->tg_q1mask & (1u << i)) sb_add(&s, "    t.z = 1.0f;\n");
            if (k->tg_normmask & (1u << i)) sb_add(&s, "    float l2 = dot(t, t); if (l2 > 0.0f) t *= rsqrt(l2);\n");
            if (k->tg_postmask & (1u << i)) sb_add(&s, "    t = mul(float4(t, 1.0f), u_post%d).xyz;\n", i);
            sb_add(&s, is_proj ? "    o_tc%d = t; }\n" : "    o_tc%d = t.xy; }\n", i);
        } else {
            int tsel = (k->tg_srcsel >> (2 * i)) & 3;
            const char *src = (tsel == 1) ? "a_tc1" : ((tsel == 2) ? "a_tc2" : "a_tc0");
            sb_add(&s, "  o_tc%d = mul(float4(%s, 0.0f, 1.0f), u_texmtx%d).xy;\n", i, src, i);
        }
    }

    sb_add(&s, "}\n");
    return s.overflow ? 0 : s.len;
}

static const char *cin_expr(int i, int s, char tmp[32]) {
    switch (i) {
    case 0: return "r0.rgb";
    case 1: return "r0.aaa";
    case 2: return "r1.rgb";
    case 3: return "r1.aaa";
    case 4: return "r2.rgb";
    case 5: return "r2.aaa";
    case 6: return "r3.rgb";
    case 7: return "r3.aaa";
    case 8: snprintf(tmp, 32, "t%d.rgb", s); return tmp;
    case 9: snprintf(tmp, 32, "t%d.aaa", s); return tmp;
    case 10: snprintf(tmp, 32, "ras%d.rgb", s); return tmp;
    case 11: snprintf(tmp, 32, "ras%d.aaa", s); return tmp;
    case 12: return "half3(1.0h)";
    case 13: return "half3(0.5h)";
    case 14: snprintf(tmp, 32, "((half4)u_konst[%d]).rgb", s); return tmp;
    default: return "half3(0.0h)";
    }
}

static const char *ain_expr(int i, int s, char tmp[32]) {
    switch (i) {
    case 0: return "r0.a";
    case 1: return "r1.a";
    case 2: return "r2.a";
    case 3: return "r3.a";
    case 4: snprintf(tmp, 32, "t%d.a", s); return tmp;
    case 5: snprintf(tmp, 32, "ras%d.a", s); return tmp;
    case 6: snprintf(tmp, 32, "((half4)u_konst[%d]).a", s); return tmp;
    default: return "0.0h";
    }
}

static void emit_swap_cg(SB *sb, const char *var, int sw) {
    static const char ch[4] = {'r', 'g', 'b', 'a'};
    int eff = (sw & 255) ^ 228;
    if (eff == 228) return; /* identity RGBA */
    sb_add(sb, "  %s = %s.%c%c%c%c;\n", var, var,
           ch[eff & 3], ch[(eff >> 2) & 3], ch[(eff >> 4) & 3], ch[(eff >> 6) & 3]);
}

static void emit_acmp_cg(SB *sb, int f, const char *ref_var, const char *dst_var) {
    switch (f) {
    case 0: sb_add(sb, "  bool %s = false;\n", dst_var); break;
    case 1: sb_add(sb, "  bool %s = (a8 < %s);\n", dst_var, ref_var); break;
    case 2: sb_add(sb, "  bool %s = (a8 == %s);\n", dst_var, ref_var); break;
    case 3: sb_add(sb, "  bool %s = (a8 <= %s);\n", dst_var, ref_var); break;
    case 4: sb_add(sb, "  bool %s = (a8 > %s);\n", dst_var, ref_var); break;
    case 5: sb_add(sb, "  bool %s = (a8 != %s);\n", dst_var, ref_var); break;
    case 6: sb_add(sb, "  bool %s = (a8 >= %s);\n", dst_var, ref_var); break;
    default: sb_add(sb, "  bool %s = true;\n", dst_var); break;
    }
}

static void emit_alpha_test_cg(SB *sb, const GxFragKey *k, const char *alpha_expr) {
    if (k->acmp0 == 7 && k->acmp1 == 7 && (k->acmp_op == 0 || k->acmp_op == 1)) return; /* ALWAYS */
    if (k->st[0].alpha_strategy) {
        /* Threshold is rounded UP to the next representable half on the CPU,
         * preserving the old rounded-byte decision for every half alpha. */
        if (k->st[0].alpha_strategy==SMBITA_ALPHA_BLEND_ZERO)
            sb_add(sb,"  if (%s < (half)u_acmp_ref.x) return half4(0.0h);\n",alpha_expr);
        else if (k->st[0].alpha_strategy==SMBITA_ALPHA_BLEND_WHITE)
            sb_add(sb,"  if (%s < (half)u_acmp_ref.x) return half4(1.0h,1.0h,1.0h,0.0h);\n",alpha_expr);
        else sb_add(sb,"  if (%s < (half)u_acmp_ref.x) discard;\n",alpha_expr);
        return;
    }
    sb_add(sb, "  float a8 = floor((float)(%s) * 255.0f + 0.5f);\n", alpha_expr);
    emit_acmp_cg(sb, k->acmp0, "u_acmp_ref.x", "ap0");
    emit_acmp_cg(sb, k->acmp1, "u_acmp_ref.y", "ap1");
    const char *comb = (k->acmp_op == 0) ? "(ap0 && ap1)" :
                       (k->acmp_op == 1) ? "(ap0 || ap1)" :
                       (k->acmp_op == 2) ? "(ap0 != ap1)" : "(ap0 == ap1)";
    sb_add(sb, "  if (!%s) discard;\n", comb);
}

static void emit_fog_cg(SB *sb, const GxFragKey *k, const char *col_var) {
    if (!k->fog_type) return;
    sb_add(sb, "  {\n");
    sb_add(sb, "    half ft = saturate((half)((v_eyez - u_fog.y) / max(u_fog.z - u_fog.y, 1e-4f)));\n");
    if (k->fog_type == 4) sb_add(sb, "    half ff = 1.0h - exp2(-8.0h * ft);\n");
    else if (k->fog_type == 5) sb_add(sb, "    half ff = 1.0h - exp2(-8.0h * ft * ft);\n");
    else if (k->fog_type == 6) sb_add(sb, "    half ff = exp2(-8.0h * (1.0h - ft));\n");
    else if (k->fog_type == 7) sb_add(sb, "    half ff = exp2(-8.0h * (1.0h - ft) * (1.0h - ft));\n");
    else sb_add(sb, "    half ff = ft;\n");
    sb_add(sb, "    %s.rgb = lerp(%s.rgb, ((half4)u_fog_color).rgb, saturate(ff));\n", col_var, col_var);
    sb_add(sb, "  }\n");
}

size_t smbita_cg_gen_frag(const GxFragKey *k, char *buf, size_t cap) {
    SB s = { buf, 0, cap, 0 };
    if (k->diagnostic_solid) {
        sb_add(&s, "half4 main() : COLOR { return half4(0.5h, 0.5h, 0.5h, 1.0h); }\n");
        return s.overflow ? 0 : s.len;
    }
    const int atlas = !k->gx_mode && !k->ui_tev && k->has_tex && k->iord[0][0] == 1;
    const unsigned materials = k->gx_mode && !k->ui_tev && !k->ind_on ?
        k->iord[0][0] : 0;
    uint8_t tc_mask = 0, tex_mask = 0;
    int need_konst = 0;
    if (!k->gx_mode || k->ui_tev) {
        if (k->has_tex) { tc_mask |= 1u; tex_mask |= 1u; }
    } else {
        for (int i = 0; i < k->tev_n; ++i) {
            const GxFragStageKey *st = &k->st[i];
            if (st->ord_map >= 0 && st->ord_map < 8 && (k->tex_valid & (1u << st->ord_map))) {
                tex_mask |= (uint8_t)(1u << st->ord_map);
                if (st->ord_tc >= 0 && st->ord_tc < 8) tc_mask |= (uint8_t)(1u << st->ord_tc);
            }
            for (int j = 0; j < 4; ++j) {
                if (st->cin[j] == 14 || st->ain[j] == 6) need_konst = 1;
            }
        }
        if (k->ind_on) {
            for (int i = 0; i < k->ind_n; ++i) {
                if (k->iord[i][0] < 8) tc_mask |= (uint8_t)(1u << k->iord[i][0]);
                if (k->iord[i][1] < 8 && (k->tex_valid & (1u << k->iord[i][1])))
                    tex_mask |= (uint8_t)(1u << k->iord[i][1]);
            }
        }
    }
    if (materials >= 2 && materials <= 7) tex_mask |= (uint8_t)((2u << materials) - 2u);

    if(k->st[1].alpha_strategy)
        sb_add(&s,"struct SmbitaFragmentFrame { float4 u_fog; float4 u_fog_color; };\n"
            "uniform SmbitaFragmentFrame smbita_fragment_frame : BUFFER[1];\n"
            "#define u_fog smbita_fragment_frame.u_fog\n#define u_fog_color smbita_fragment_frame.u_fog_color\n");
    sb_add(&s, "half4 main(\n");
    sb_add(&s, "  half4 v_col : COLOR0");
    int tslot = 0;
    for (int i = 0; i < 8; ++i) {
        if (tc_mask & (1u << i)) {
            if (k->tc_proj_mask & (1u << i))
                sb_add(&s, ",\n  float3 v_tc%d : TEXCOORD%d", i, tslot++);
            else
                sb_add(&s, ",\n  float2 v_tc%d : TEXCOORD%d", i, tslot++);
        }
    }
    if (k->fog_type) sb_add(&s, ",\n  float v_eyez : TEXCOORD%d", tslot++);
    if (atlas) sb_add(&s, ",\n  float4 v_atlas : TEXCOORD%d", tslot++);
    if (materials >= 2 && materials <= 7)
        sb_add(&s, ",\n  float v_material : TEXCOORD%d", tslot++);
    if (k->uvclamp) sb_add(&s, ",\n  float4 v_uvrect : TEXCOORD%d", tslot++);
    for (int i = 0; i < 8; ++i) {
        if (tex_mask & (1u << i)) sb_add(&s, ",\n  uniform sampler2D u_tex%d : TEXUNIT%d", i, i);
    }
    if (!k->gx_mode || k->ui_tev) {
        if (k->ui_tev) {
            sb_add(&s, ",\n  uniform float4 u_tev_c0,\n  uniform float4 u_tev_c1");
            sb_add(&s, ",\n  uniform float2 u_acmp_ref");
        }
        if (k->uvclamp) sb_add(&s, ",\n  uniform float2 u_efb_scale");
    } else {
        sb_add(&s, ",\n  uniform float4 u_reg[4]");
        if (need_konst) sb_add(&s, ",\n  uniform float4 u_konst[8]");
        if (!(k->acmp0 == 7 && k->acmp1 == 7 && (k->acmp_op == 0 || k->acmp_op == 1)))
            sb_add(&s, ",\n  uniform float2 u_acmp_ref");
        if (k->ind_on) {
            sb_add(&s, ",\n  uniform float4 u_imtx[6]");
            for (int i = 0; i < 8; ++i) {
                if (tex_mask & (1u << i)) sb_add(&s, ",\n  uniform float2 u_texsize%d", i);
            }
        }
    }
    if (k->fog_type && !k->st[1].alpha_strategy) sb_add(&s, ",\n  uniform float4 u_fog,\n  uniform float4 u_fog_color");
    sb_add(&s, "\n) : COLOR {\n");

    if (!k->gx_mode || k->ui_tev) {
        sb_add(&s, "  half4 col = v_col;\n");
        if (k->has_tex) {
            if (atlas) {
                sb_add(&s, "  float2 uv = lerp(frac(v_tc0), saturate(v_tc0), step(0.0f, v_atlas.xy));\n"
                           "  uv = lerp(1.0f - abs(2.0f * frac(0.5f * v_tc0) - 1.0f), uv, step(0.0f, v_atlas.zw));\n"
                           "  half4 tex = (half4)tex2D(u_tex0, abs(v_atlas.xy) + uv * abs(v_atlas.zw));\n");
            } else if (k->uvclamp) {
                sb_add(&s, "  float2 uv = v_tc0.xy;\n");
                sb_add(&s, "  float2 pad = max(abs(ddx(uv)), abs(ddy(uv))) * 0.5f * u_efb_scale;\n");
                sb_add(&s, "  float2 lo = v_uvrect.xy + pad, hi = v_uvrect.zw - pad;\n");
                sb_add(&s, "  uv = clamp(uv, min(lo, hi), max(lo, hi));\n");
                sb_add(&s, "  half4 tex = (half4)tex2D(u_tex0, uv);\n");
            } else {
                sb_add(&s, "  half4 tex = (half4)tex2D(u_tex0, v_tc0.xy);\n");
            }
            if (k->ui_tev) {
                sb_add(&s, "  col = saturate(tex * (half4)u_tev_c0 + (half4)u_tev_c1);\n");
                emit_alpha_test_cg(&s, k, "col.a");
            } else {
                sb_add(&s, "  col *= tex;\n");
            }
        }
        emit_fog_cg(&s, k, "col");
        sb_add(&s, "  return col;\n}\n");
        return s.overflow ? 0 : s.len;
    }

    /* 3D GXFX specialized multi-stage TEV */
    sb_add(&s, "  half4 r0 = (half4)u_reg[0], r1 = (half4)u_reg[1], r2 = (half4)u_reg[2], r3 = (half4)u_reg[3];\n");
    for (int i = 0; i < 8; ++i) {
        if ((tc_mask & (1u << i)) && (k->tc_proj_mask & (1u << i))) {
            sb_add(&s, "  float2 uv%d = (abs(v_tc%d.z) > 1e-6f) ? (v_tc%d.xy / v_tc%d.z) : v_tc%d.xy;\n", i, i, i, i, i);
        }
    }

    if (k->ind_on) {
        for (int i = 0; i < k->ind_n; ++i) {
            int ic = k->iord[i][0], im = k->iord[i][1];
            int ss = k->iord[i][2], st = k->iord[i][3];
            if (ic < 8 && im < 8 && (tex_mask & (1u << im))) {
                const char *uvn = (k->tc_proj_mask & (1u << ic)) ? "uv" : "v_tc";
                sb_add(&s, "  float3 ind%d = tex2D(u_tex%d, %s%d * float2(%g, %g)).abg * 255.0f;\n",
                       i, im, uvn, ic, (double)(1.0f / (float)(1 << ss)), (double)(1.0f / (float)(1 << st)));
            } else {
                sb_add(&s, "  float3 ind%d = float3(0.0f);\n", i);
            }
        }
    }

    for (int st_idx = 0; st_idx < k->tev_n; ++st_idx) {
        const GxFragStageKey *st = &k->st[st_idx];
        /* Texture sample */
        if (st->ord_map >= 0 && st->ord_map < 8 && (tex_mask & (1u << st->ord_map)) && st->ord_tc >= 0 && st->ord_tc < 8) {
            int tc = st->ord_tc, tm = st->ord_map;
            const char *uvn = (k->tc_proj_mask & (1u << tc)) ? "uv" : "v_tc";
            if (materials >= 2 && materials <= 7 && st_idx == 0) {
                /* Each triangle has a constant selector. Compute gradients
                 * outside the branch so mip selection still uses live UVs. */
                sb_add(&s, "  float2 batch_uv = %s%d;\n"
                           "  float2 batch_dx = ddx(batch_uv), batch_dy = ddy(batch_uv);\n"
                           "  half4 t0;\n", uvn, tc);
                for (unsigned m = 1; m <= materials; ++m) {
                    if (m == materials) sb_add(&s, "  else ");
                    else sb_add(&s, "  %sif (v_material < %u.5f) ", m == 1 ? "" : "else ", m);
                    sb_add(&s, "t0 = (half4)tex2D(u_tex%u, batch_uv, batch_dx, batch_dy);\n", m);
                }
            } else if ((k->ind_on & (1u << st_idx)) != 0) {
                int ist = st->tind[0] & 3;
                int bias = (st->tind[0] >> 4) & 7;
                int mid = st->tind[1];
                sb_add(&s, "  float2 st_uv%d = %s%d;\n", st_idx, uvn, tc);
                if (ist < k->ind_n && mid >= 1 && mid <= 3) {
                    int mi = mid - 1;
                    sb_add(&s, "  {\n");
                    sb_add(&s, "    float3 iv = ind%d;\n", ist);
                    if (bias & 1) sb_add(&s, "    iv.x -= 128.0f;\n");
                    if (bias & 2) sb_add(&s, "    iv.y -= 128.0f;\n");
                    if (bias & 4) sb_add(&s, "    iv.z -= 128.0f;\n");
                    sb_add(&s, "    float4 m0 = u_imtx[%d], m1 = u_imtx[%d];\n", mi * 2, mi * 2 + 1);
                    sb_add(&s, "    float2 d_uv = float2(dot(m0.xyz, iv), dot(m1.xyz, iv)) * exp2(m0.w);\n");
                    sb_add(&s, "    st_uv%d += d_uv / max(u_texsize%d, float2(1.0f));\n", st_idx, tm);
                    sb_add(&s, "  }\n");
                }
                sb_add(&s, "  half4 t%d = (half4)tex2D(u_tex%d, st_uv%d);\n", st_idx, tm, st_idx);
            } else {
                /* Direct non-dependent fetch when tc is non-projective (enables SGX543 hardware prefetch!) */
                sb_add(&s, "  half4 t%d = (half4)tex2D(u_tex%d, %s%d);\n", st_idx, tm, uvn, tc);
            }
        } else {
            sb_add(&s, "  half4 t%d = half4(1.0h);\n", st_idx);
        }
        sb_add(&s, "  half4 ras%d = %s;\n", st_idx, st->ord_ras ? "v_col" : "half4(0.0h)");
        if (st->ord_swap != 0) {
            emit_swap_cg(&s, (char[16]){'t', (char)('0' + st_idx), 0}, st->ord_swap & 255);
            emit_swap_cg(&s, (char[16]){'r', 'a', 's', (char)('0' + st_idx), 0}, (st->ord_swap >> 8) & 255);
        }

        char ca[32], cb[32], cc[32], cd[32];
        const char *ea = cin_expr(st->cin[0], st_idx, ca);
        const char *eb = cin_expr(st->cin[1], st_idx, cb);
        const char *ec = cin_expr(st->cin[2], st_idx, cc);
        const char *ed = cin_expr(st->cin[3], st_idx, cd);

        char aa[32], ab[32], ac[32], ad[32];
        const char *efa = ain_expr(st->ain[0], st_idx, aa);
        const char *efb = ain_expr(st->ain[1], st_idx, ab);
        const char *efc = ain_expr(st->ain[2], st_idx, ac);
        const char *efd = ain_expr(st->ain[3], st_idx, ad);

        const char *cbias = (st->cop[1] == 1) ? " + 0.5h" : ((st->cop[1] == 2) ? " - 0.5h" : "");
        const char *cscale = (st->cop[2] == 1) ? " * 2.0h" : ((st->cop[2] == 2) ? " * 4.0h" : ((st->cop[2] == 3) ? " * 0.5h" : ""));
        const char *abias = (st->aop[1] == 1) ? " + 0.5h" : ((st->aop[1] == 2) ? " - 0.5h" : "");
        const char *ascale = (st->aop[2] == 1) ? " * 2.0h" : ((st->aop[2] == 2) ? " * 4.0h" : ((st->aop[2] == 3) ? " * 0.5h" : ""));

        sb_add(&s, "  half3 cm%d = lerp(%s, %s, %s);\n", st_idx, ea, eb, ec);
        sb_add(&s, "  half3 cr%d = (%s %c cm%d%s)%s;\n", st_idx, ed, (st->cop[0] == 1) ? '-' : '+', st_idx, cbias, cscale);
        if (st->cop[3] & 1) sb_add(&s, "  cr%d = saturate(cr%d);\n", st_idx, st_idx);
        else sb_add(&s, "  cr%d = clamp(cr%d, -4.0h, 4.0h);\n", st_idx, st_idx);

        sb_add(&s, "  half am%d = lerp(%s, %s, %s);\n", st_idx, efa, efb, efc);
        sb_add(&s, "  half ar%d = (%s %c am%d%s)%s;\n", st_idx, efd, (st->aop[0] == 1) ? '-' : '+', st_idx, abias, ascale);
        if (st->aop[3] & 1) sb_add(&s, "  ar%d = saturate(ar%d);\n", st_idx, st_idx);
        else sb_add(&s, "  ar%d = clamp(ar%d, -4.0h, 4.0h);\n", st_idx, st_idx);

        int cdst = (st->cop[3] >> 1) & 3;
        int adst = (st->aop[3] >> 1) & 3;
        sb_add(&s, "  r%d.rgb = cr%d; r%d.a = ar%d;\n", cdst, st_idx, adst, st_idx);
    }

    int last_c = (k->st[k->tev_n - 1].cop[3] >> 1) & 3;
    int last_a = (k->st[k->tev_n - 1].aop[3] >> 1) & 3;
    sb_add(&s, "  half4 outc = saturate(half4(r%d.rgb, r%d.a));\n", last_c, last_a);
    emit_alpha_test_cg(&s, k, "outc.a");
    emit_fog_cg(&s, k, "outc");
    sb_add(&s, "  return outc;\n}\n");
    return s.overflow ? 0 : s.len;
}

static uint32_t bank_word(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static SceGxmProgram *shader_from_bank(int is_frag, uint64_t hash, FILE *log) {
    static unsigned char *bank;
    static unsigned count;
    static size_t capacity;
    static int attempted;
    if (!attempted) {
        attempted = 1;
        FILE *f = fopen("app0:gxm_bank.bin", "rb");
        if (f) {
            if (fseek(f, 0, SEEK_END) == 0) {
                long size = ftell(f);
                if (size >= 8 && size <= 8 * 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0) {
                    capacity = (size_t)size;
                    bank = malloc(capacity);
                    if (bank && fread(bank, 1, capacity, f) == capacity && memcmp(bank, "GXB5", 4) == 0)
                        count = bank_word(bank + 4);
                    if (!count || count > (capacity - 8) / 20) {
                        free(bank);
                        bank = NULL;
                        count = 0;
                    }
                }
            }
            fclose(f);
        }
        if (bank && log) fprintf(log, "GXM packed shader cache ready (%u programs)\n", count);
    }

    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *entry = bank + 8 + i * 20;
        uint64_t key = bank_word(entry) | ((uint64_t)bank_word(entry + 4) << 32);
        if (key != hash || bank_word(entry + 8) != (unsigned)is_frag) continue;
        uint32_t offset = bank_word(entry + 12), size = bank_word(entry + 16);
        if (offset < 8 + count * 20 || offset > capacity || size < 16 ||
            size > 512 * 1024 || size > capacity - offset || memcmp(bank + offset, "GXP\0", 4) != 0)
            return NULL;
        void *copy = malloc(size);
        if (copy) memcpy(copy, bank + offset, size);
        return copy;
    }
    return NULL;
}

static SceGxmProgram *cg_compile_or_load(int is_frag, uint64_t hash, const char *cg_src,
                                       FILE *log, int precise) {
    /* Experimental shared-buffer sources must not alias another declaration
     * under the same structural key. This runs on program creation, not draws.
     * Leave the established default-buffer bank namespace unchanged. */
    if(strstr(cg_src,"SmbitaVertexFrame") || strstr(cg_src,"SmbitaFragmentFrame"))
        hash^=smbita_cg_hash_bytes(cg_src,strlen(cg_src));
    /* Depth resolve must not share code compiled with fast precision. */
    if (precise) hash ^= 0x5052454349534531ULL;
    uint64_t started = smbita_load_prof_start();
    SceGxmProgram *bundled = shader_from_bank(is_frag, hash, log);
    if (bundled) {
        smbita_load_prof_end(LOAD_SHADER_CACHE, started);
        return bundled;
    }
    static int dir_made = 0;
    if (!dir_made) {
        sceIoMkdir(SMBITA_DATA_DIR "/gxm_sc", 0777);
        dir_made = 1;
    }
    char path[256];
    const char *roots[2] = { "app0:gxm_sc", SMBITA_DATA_DIR "/gxm_sc" };
    for (int r = 0; r < 2; ++r) {
        snprintf(path, sizeof path, "%s/%s_%016llx.gxp",
                 roots[r], is_frag ? "f5" : "v5", (unsigned long long)hash);
        FILE *f = fopen(path, "rb");
        if (f) {
            if (fseek(f, 0, SEEK_END) == 0) {
                long sz = ftell(f);
                if (sz > 0 && sz <= 512 * 1024) {
                    rewind(f);
                    void *buf = malloc((size_t)sz);
                    if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
                        fclose(f);
                        smbita_load_prof_end(LOAD_SHADER_CACHE, started);
                        return (SceGxmProgram *)buf;
                    }
                    free(buf);
                }
            }
            fclose(f);
        }
    }

    smbita_load_prof_end(LOAD_SHADER_CACHE, started);
    started = sceKernelGetSystemTimeWide();
    uint32_t sz = (uint32_t)strlen(cg_src);
    SceGxmProgram *p = shark_compile_shader_extended(
        cg_src, &sz,
        is_frag ? SHARK_FRAGMENT_SHADER : SHARK_VERTEX_SHADER,
        SHARK_OPT_FAST, precise ? 0 : 1, precise ? 0 : 1, 0);
    smbita_hitch_span_end(LOAD_SHADER_COMPILE, started);
    if (!p) {
        if (log) {
            const SceShaccCgCompileOutput *output=shark_get_internal_compile_output();
            if(output) for(unsigned i=0;i<output->diagnosticCount;++i) {
                const SceShaccCgDiagnosticMessage *message=output->diagnostics+i;
                fprintf(log,"GXM compiler level=%d line=%d: %s\n",(int)message->level,
                    message->location?(int)message->location->lineNumber:-1,message->message);
            }
            fprintf(log, "GXM shark compile FAILED (%c %016llx)\n%s\n",
                    is_frag ? 'f' : 'v', (unsigned long long)hash, cg_src);
            fflush(log);
        }
        shark_clear_output();
        if (smbita_load_prof_enabled) smbita_load_prof_end(LOAD_SHADER_COMPILE, started);
        return NULL;
    }
    void *copy = malloc(sz);
    if (copy) {
        memcpy(copy, p, sz);
        FILE *wf = fopen(path, "wb");
        if (wf) { fwrite(copy, 1, sz, wf); fclose(wf); }
    }
    shark_clear_output();
    if (smbita_load_prof_enabled) smbita_load_prof_end(LOAD_SHADER_COMPILE, started);
    return (SceGxmProgram *)copy;
}

SceGxmProgram *smbita_cg_compile_or_load(int is_frag, uint64_t hash, const char *src, FILE *log) {
    return cg_compile_or_load(is_frag, hash, src, log, 0);
}

SceGxmProgram *smbita_cg_compile_or_load_precise(int is_frag, uint64_t hash, const char *src, FILE *log) {
    return cg_compile_or_load(is_frag, hash, src, log, 1);
}
