#include "gxm_internal.h"

/* Consecutive stage submissions retain their triangle order and native
 * fragment program. Only the source of the two vertex matrices changes. */
enum { PLATFORM_MESHES = 96, PLATFORM_VERTICES = 2048, PLATFORM_BYTES = 1024 * 1024 };

typedef struct {
    const float *source;
    unsigned count, primitive;
} PlatformSpan;

typedef struct {
    PlatformSpan span[SMBITA_PLATFORM_PARTS];
    unsigned parts;
    const float *vbo;
} PlatformMesh;

static struct {
    VertEntry *vertex;
    FragEntry *fragment;
    SceGxmFragmentProgram *program;
    GxmTexture *textures[8];
    GxDrawConsts draw;
    GxTevConsts tev;
    float mv[SMBITA_PLATFORM_PARTS][16], nrm[SMBITA_PLATFORM_PARTS][16];
    PlatformSpan span[SMBITA_PLATFORM_PARTS];
    unsigned parts, vertices;
    int no_cull;
} platform;

static PlatformMesh platform_meshes[PLATFORM_MESHES];
GpuMem platform_geometry;
static unsigned platform_mesh_count, platform_generation, platform_bytes;
static unsigned platform_candidates, platform_batches, platform_saved, platform_fallback;
static unsigned platform_failures[6];
unsigned smbita_moving_platform_group;

static unsigned platform_triangle_vertices(unsigned primitive, unsigned n) {
    switch (primitive) {
    case GXD_TRIANGLES: return n - n % 3u;
    case GXD_TRISTRIP:
    case GXD_TRIFAN: return n >= 3 ? (n - 2u) * 3u : 0;
    case GXD_QUADS: return n / 4u * 6u;
    default: return 0;
    }
}

static unsigned platform_source_index(unsigned primitive, unsigned vertex) {
    const unsigned triangle = vertex / 3u, corner = vertex % 3u;
    if (primitive == GXD_TRISTRIP)
        return triangle + ((triangle & 1u) && corner < 2u ? 1u - corner : corner);
    if (primitive == GXD_TRIFAN) return corner ? triangle + corner : 0;
    if (primitive == GXD_QUADS) {
        static const unsigned quad[] = {0, 1, 2, 0, 2, 3};
        return vertex / 6u * 4u + quad[vertex % 6u];
    }
    return vertex;
}

static int platform_same_mesh(const PlatformMesh *mesh, unsigned parts) {
    if (mesh->parts != parts) return 0;
    for (unsigned i = 0; i < parts; ++i) {
        const PlatformSpan *a = mesh->span + i, *b = platform.span + i;
        if (a->source != b->source || a->count != b->count || a->primitive != b->primitive) return 0;
    }
    return 1;
}

static const float *platform_mesh(unsigned parts) {
    if (platform_generation != gxm.static_vbo_generation) {
        platform_generation = gxm.static_vbo_generation;
        platform_mesh_count = platform_bytes = 0;
    }
    for (unsigned i = 0; i < platform_mesh_count; ++i)
        if (platform_same_mesh(platform_meshes + i, parts)) return platform_meshes[i].vbo;
    const unsigned bytes = platform.vertices * 64u;
    if (platform_mesh_count == PLATFORM_MESHES || bytes > PLATFORM_BYTES - platform_bytes) return NULL;
    if (!platform_geometry.ptr &&
        !gpu_alloc(&platform_geometry, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, PLATFORM_BYTES, 0)) return NULL;

    float *cpu = malloc(bytes);
    if (!cpu) return NULL;
    float *dst = cpu;
    for (unsigned part = 0; part < parts; ++part) {
        const PlatformSpan *span = platform.span + part;
        const unsigned vertices = platform_triangle_vertices(span->primitive, span->count);
        for (unsigned i = 0; i < vertices; ++i, dst += 16) {
            const unsigned source = platform_source_index(span->primitive, i);
            memcpy(dst, span->source + source * 16u, 64u);
            dst[15] = (float)part;
        }
    }
    float *vbo = (void *)((char *)platform_geometry.ptr + platform_bytes);
    memcpy(vbo, cpu, bytes);
    free(cpu);
    PlatformMesh *mesh = platform_meshes + platform_mesh_count++;
    memcpy(mesh->span, platform.span, parts * sizeof *mesh->span);
    mesh->parts = parts;
    mesh->vbo = vbo;
    platform_bytes += bytes;
    return vbo;
}

static int platform_uniforms_match(const UniformPlan *plan, const GxDrawConsts *draw,
                                   const GxTevConsts *tev) {
    const size_t first_matrix = offsetof(GxDrawConsts, mv);
    const size_t next_uniform = offsetof(GxDrawConsts, texmtx);
    for (unsigned i = 0; i < plan->count; ++i) {
        const UniformCopy *copy = plan->copy + i;
        const size_t start = copy->source_offset, bytes = copy->count * sizeof(float);
        if (copy->source == UNIFORM_DRAW) {
            const char *a = (const char *)&platform.draw, *b = (const char *)draw;
            const size_t end = start + bytes;
            const size_t prefix = end < first_matrix ? end : first_matrix;
            const size_t suffix = start > next_uniform ? start : next_uniform;
            if ((prefix > start && memcmp(a + start, b + start, prefix - start)) ||
                (end > suffix && memcmp(a + suffix, b + suffix, end - suffix))) return 0;
        } else if (copy->source == UNIFORM_TEV) {
            if (memcmp((const char *)&platform.tev + start, (const char *)tev + start, bytes)) return 0;
        } else if (copy->source == UNIFORM_ALPHA_REFS || copy->source == UNIFORM_ALPHA_THRESHOLD) {
            if (memcmp(platform.draw.acmp, draw->acmp, sizeof draw->acmp)) return 0;
        }
    }
    return 1;
}

static int platform_emit(unsigned parts) {
    unsigned blend = 0, found = 0;
    for (unsigned i = 0; i < platform.fragment->n_blends; ++i) {
        if (platform.fragment->blends[i].fprog != platform.program) continue;
        blend = platform.fragment->blends[i].blend_key;
        found = 1;
        break;
    }
    if (!found) { ++platform_failures[0]; return 0; }
    GxVertKey key = platform.vertex->key;
    key.depth_clamp |= SMBITA_VERTEX_PLATFORM;
    VertEntry *vertex = get_vert_prog(&key);
    if (!vertex) { ++platform_failures[1]; return 0; }
    const unsigned uniform_bytes = sceGxmProgramGetDefaultUniformBufferSize(vertex->prog);
    _Alignas(16) float uniforms[1024];
    if (!uniform_bytes || uniform_bytes > sizeof uniforms) { ++platform_failures[2]; return 0; }
    memset(uniforms, 0, uniform_bytes);
    uniform_plan_upload(&vertex->uniforms, uniforms, &platform.draw, &platform.tev, platform.textures);
    static const char *const names[][2] = {{"u_mv1", "u_nrm1"}, {"u_mv2", "u_nrm2"}, {"u_mv3", "u_nrm3"}};
    for (unsigned i = 1; i < parts; ++i) {
        const SceGxmProgramParameter *mv = sceGxmProgramFindParameterByName(vertex->prog, names[i - 1][0]);
        const SceGxmProgramParameter *nrm = sceGxmProgramFindParameterByName(vertex->prog, names[i - 1][1]);
        if (!mv || sceGxmSetUniformDataF(uniforms, mv, 0, 16, platform.mv[i]) < 0 ||
            (nrm && sceGxmSetUniformDataF(uniforms, nrm, 0, 16, platform.nrm[i]) < 0)) {
            ++platform_failures[3];
            return 0;
        }
    }
    const float *vbo = platform_mesh(parts);
    if (!vbo) { ++platform_failures[4]; return 0; }
    SceGxmFragmentProgram *program = get_blended_frag(platform.fragment, vertex, blend);
    if (!program) { ++platform_failures[5]; return 0; }
    submit_draw_with_blob(vertex, platform.fragment, program, &platform.draw, &platform.tev,
                          platform.textures, GXD_TRIANGLES, platform.no_cull, vbo, NULL,
                          platform.vertices, (UniformTags){0}, NULL, 0, uniforms, uniform_bytes);
    return 1;
}

void platform_flush(void) {
    const unsigned parts = platform.parts;
    if (!parts) return;
    platform.parts = 0;
    if (parts > 1 && platform_emit(parts)) {
        ++platform_batches;
        platform_saved += parts - 1;
        return;
    }
    if (parts > 1) ++platform_fallback;
    for (unsigned i = 0; i < parts; ++i) {
        const PlatformSpan *span = platform.span + i;
        memcpy(platform.draw.mv, platform.mv[i], sizeof platform.draw.mv);
        memcpy(platform.draw.nrm, platform.nrm[i], sizeof platform.draw.nrm);
        submit_draw_with_blob(platform.vertex, platform.fragment, platform.program, &platform.draw,
                              &platform.tev, platform.textures, span->primitive, platform.no_cull,
                              span->source, NULL, span->count, (UniformTags){0}, NULL, 0, NULL, 0);
    }
}

int platform_record(VertEntry *vertex, FragEntry *fragment, SceGxmFragmentProgram *program,
                           const GxDrawConsts *draw, const GxTevConsts *tev, GxmTexture *const tex[8],
                           int primitive, int no_cull, const void *stream, unsigned n) {
    if (!smbita_moving_platform_group || !vertex->key.gx_mode || draw->mode[1] ||
        !gxm.depth_upd || diagnostic.trace_current ||
        vertex->key.has_uvrect || (vertex->key.depth_clamp & ~3u)) return 0;
    const uintptr_t address = (uintptr_t)stream, base = (uintptr_t)gxm.static_vbo.ptr;
    if (address < base || address - base >= gxm.static_vbo_pos ||
        n > (gxm.static_vbo_pos - (address - base)) / 64u) return 0;
    for (unsigned coords = vertex->key.tc_mask; coords; coords &= coords - 1u) {
        const unsigned index = __builtin_ctz(coords);
        if (((vertex->key.tg_srcsel >> (index * 2)) & 3) == 2) return 0;
    }
    const unsigned vertices = platform_triangle_vertices((unsigned)primitive, n);
    if (!vertices || vertices > PLATFORM_VERTICES) return 0;
    ++platform_candidates;
    if (platform.parts && (platform.parts == SMBITA_PLATFORM_PARTS ||
        platform.vertices + vertices > PLATFORM_VERTICES || platform.vertex != vertex ||
        platform.fragment != fragment || platform.program != program || platform.no_cull != no_cull ||
        memcmp(platform.textures, tex, sizeof platform.textures) ||
        !platform_uniforms_match(&vertex->uniforms, draw, tev) ||
        !platform_uniforms_match(&fragment->uniforms, draw, tev))) platform_flush();
    if (!platform.parts) {
        platform.vertex = vertex;
        platform.fragment = fragment;
        platform.program = program;
        platform.no_cull = no_cull;
        platform.draw = *draw;
        platform.tev = *tev;
        platform.vertices = 0;
        memcpy(platform.textures, tex, sizeof platform.textures);
    }
    const unsigned part = platform.parts++;
    platform.span[part] = (PlatformSpan){stream, n, (unsigned)primitive};
    memcpy(platform.mv[part], draw->mv, sizeof draw->mv);
    memcpy(platform.nrm[part], draw->nrm, sizeof draw->nrm);
    platform.vertices += vertices;
    return 1;
}

void smbita_moving_platform_end(void) {
    if (platform.parts) flush_batch();
}

void platform_report(void) {
    if (!(smbita_scene_quality_mask() & SMBITA_MOVING_PLATFORMS)) return;
    char line[220];
    int n = snprintf(line, sizeof line,
        "GXM platforms frame=%u eligible=%u batches=%u saved=%u fallback=%u bytes=%u failures=%u/%u/%u/%u/%u/%u",
        gxm.prof_frames, platform_candidates, platform_batches, platform_saved, platform_fallback,
        platform_bytes, platform_failures[0], platform_failures[1], platform_failures[2],
        platform_failures[3], platform_failures[4], platform_failures[5]);
    if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, (size_t)n);
    platform_candidates = platform_batches = platform_saved = platform_fallback = 0;
    memset(platform_failures, 0, sizeof platform_failures);
}

/* Retain resolved native programs for guarded, resident GMA shapes.
 * No GX command record/replay. The first pass keeps the original material
 * setters and uses their final inputs as the ownership boundary. */
extern const void *g_smbita_native_shape __attribute__((weak));


static NativeDrawPacket native_packets[NATIVE_PACKET_COUNT];

static uint16_t native_texture_alpha(const GxmTexture *texture)
{
    if (!texture) return 0;
    return (uint16_t)(256u | texture->min_alpha |
        (texture->fmt == SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB ? 512u : 0u));
}

static int native_same_float(const float *a,const float *b)
{
    return !memcmp(a,b,sizeof *a);
}

NativeDrawPacket *native_packet_slot(const GxDrawCall *d, unsigned render)
{
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    uintptr_t va = (uintptr_t)d->verts, base = (uintptr_t)gxm.static_vbo.ptr;
    if (!native_packets_enabled || !&g_smbita_native_shape || !g_smbita_native_shape ||
        !base || va < base || va-base >= gxm.static_vbo_pos || d->rects ||
        !c->mode[0] || c->mode[1] || !gxm.depth_upd || t->misc[1] || t->misc[0] < 1 || t->misc[0] > NATIVE_PACKET_STAGES ||
        diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (render != STAGE_RENDER_NORMAL && render != STAGE_RENDER_SAFE_ALPHA))
        return NULL;

    /* Geometry and pipeline owners choose the slot. Full inputs are compared
     * on a candidate hit. Collisions can only cut the hit rate. */
    uintptr_t slot = ((va-base)/64u) ^ ((uintptr_t)g_smbita_native_shape>>5);
    slot ^= slot>>10;
    return &native_packets[slot & (NATIVE_PACKET_COUNT-1u)];
}

int native_packet_match(const NativeDrawPacket *p, const GxDrawCall *d, unsigned render)
{
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    if (!p->fp || p->shape != g_smbita_native_shape || p->vertices != d->verts ||
        p->generation != gxm.static_vbo_generation ||
        p->nverts != d->nverts || p->prim != d->prim || p->depth_clamp != d->depth_clamp ||
        p->depth_write != gxm.depth_upd || p->blend_key != gxm.blend_key || p->render != render ||
        p->blend_type != gxm.blend_type || p->blend_src != gxm.blend_src ||
        p->blend_dst != gxm.blend_dst || p->blend_op != gxm.blend_op ||
        p->stages != (unsigned)t->misc[0] || !native_same_float(&p->fog_type,&c->fog[0]) ||
        !native_same_float(&p->mat_alpha,&t->mat[3]) ||
        memcmp(p->mode,c->mode,sizeof p->mode) || memcmp(p->tg,c->tg,sizeof p->tg) ||
        memcmp(p->tg2,c->tg2,sizeof p->tg2) || memcmp(p->acmp,c->acmp,sizeof p->acmp) ||
        memcmp(p->chan,t->chan,sizeof p->chan) || memcmp(p->chanfn,t->chanfn,sizeof p->chanfn))
        return 0;
    for (unsigned i=0;i<4;++i)
        if (!native_same_float(&p->reg_alpha[i],&t->reg[i][3])) return 0;
    for (unsigned i=0;i<p->stages;++i) {
        const NativePacketStage *s = &p->stage[i];
        if (memcmp(s->ord,t->ord[i],sizeof s->ord) || memcmp(s->cin,t->cin[i],sizeof s->cin) ||
            memcmp(s->ain,t->ain[i],sizeof s->ain) || memcmp(s->cop,t->cop[i],sizeof s->cop) ||
            memcmp(s->aop,t->aop[i],sizeof s->aop) || !native_same_float(&s->konst_alpha,&t->konst[i][3]))
            return 0;
    }
    for (unsigned mask=(unsigned)c->tg2[1]&255u;mask;mask&=mask-1u) {
        unsigned i=(unsigned)__builtin_ctz(mask);
        if (p->texture_alpha[i] != native_texture_alpha(gxm.bound[i])) return 0;
    }
    return 1;
}

void native_packet_save(NativeDrawPacket *p, const GxDrawCall *d, unsigned render,
                               VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                               unsigned alpha_elided, unsigned alpha_strategy, unsigned blend_elided,
                               int retain_fragment_blob)
{
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    p->shape=g_smbita_native_shape; p->vertices=d->verts; p->generation=gxm.static_vbo_generation;
    p->nverts=d->nverts; p->prim=d->prim; p->depth_clamp=d->depth_clamp; p->depth_write=gxm.depth_upd;
    p->blend_key=gxm.blend_key; p->render=render; p->stages=(unsigned)t->misc[0];
    p->blend_type=gxm.blend_type; p->blend_src=gxm.blend_src;
    p->blend_dst=gxm.blend_dst; p->blend_op=gxm.blend_op;
    p->fog_type=c->fog[0]; p->mat_alpha=t->mat[3];
    memcpy(p->mode,c->mode,sizeof p->mode);
    memcpy(p->tg,c->tg,sizeof p->tg);
    memcpy(p->tg2,c->tg2,sizeof p->tg2);
    memcpy(p->acmp,c->acmp,sizeof p->acmp);
    memcpy(p->chan,t->chan,sizeof p->chan);
    memcpy(p->chanfn,t->chanfn,sizeof p->chanfn);
    for (unsigned i=0;i<4;++i) p->reg_alpha[i]=t->reg[i][3];
    for (unsigned i=0;i<p->stages;++i) {
        NativePacketStage *s=&p->stage[i];
        memcpy(s->ord,t->ord[i],sizeof s->ord);
        memcpy(s->cin,t->cin[i],sizeof s->cin);
        memcpy(s->ain,t->ain[i],sizeof s->ain);
        memcpy(s->cop,t->cop[i],sizeof s->cop);
        memcpy(s->aop,t->aop[i],sizeof s->aop);
        s->konst_alpha=t->konst[i][3];
    }
    for (unsigned i=0;i<8;++i) p->texture_alpha[i]=native_texture_alpha(gxm.bound[i]);
    p->ve=ve; p->fe=fe; p->fp=fp;
    p->alpha_elided=alpha_elided; p->alpha_strategy=alpha_strategy; p->blend_elided=blend_elided;
    p->fragment_bytes=0;
    if (!retain_fragment_blob || !fe->has_unifs || !fe->uniforms.count) return;
    const unsigned bytes = sceGxmProgramGetDefaultUniformBufferSize(fe->prog);
    if (!bytes || bytes > sizeof p->fragment) return;
    for (unsigned i=0;i<fe->uniforms.count;++i) {
        const UniformCopy *copy=&fe->uniforms.copy[i];
        if (!copy->fast || copy->destination_offset + copy->count * sizeof(float) > bytes)
            return;
        for (unsigned j=0;j<i;++j) {
            const UniformCopy *previous=&fe->uniforms.copy[j];
            if (copy->destination_offset < previous->destination_offset+previous->count*sizeof(float) &&
                previous->destination_offset < copy->destination_offset+copy->count*sizeof(float))
                return;
        }
    }
    p->fragment_bytes = bytes;
    memset(p->fragment,0,p->fragment_bytes);
}

void native_packet_fragment_update(NativeDrawPacket *p, const GxDrawConsts *c,
                                          const GxTevConsts *t, int first)
{
    if (!p->fragment_bytes) return;
    const UniformPlan *plan=&p->fe->uniforms;
    for (unsigned i=0;i<plan->count;++i) {
        const UniformCopy *copy=&plan->copy[i];
        const void *value;
        float pair[2];
        switch (copy->source) {
        case UNIFORM_DRAW: value=(const char *)c+copy->source_offset; break;
        case UNIFORM_TEV: value=(const char *)t+copy->source_offset; break;
        case UNIFORM_TEXTURE_SIZE: {
            const GxmTexture *texture=gxm.bound[copy->source_offset];
            pair[0]=texture ? (float)texture->w : 1.0f;
            pair[1]=texture ? (float)texture->h : 1.0f;
            value=pair;
            break;
        }
        case UNIFORM_ALPHA_REFS:
            if (!first) continue;
            pair[0]=(float)(c->acmp[3]&255);
            pair[1]=(float)((c->acmp[3]>>8)&255);
            value=pair;
            break;
        case UNIFORM_ALPHA_THRESHOLD:
            if (!first) continue;
            pair[0]=smbita_gx_alpha_threshold(c); pair[1]=0.0f;
            value=pair;
            break;
        default: p->fragment_bytes=0; return;
        }
        char *dest=(char *)p->fragment+copy->destination_offset;
        size_t size=copy->count*sizeof(float);
        if (first || memcmp(dest,value,size)) memcpy(dest,value,size);
    }
}
