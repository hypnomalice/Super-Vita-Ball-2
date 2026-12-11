/* Retain resolved native programs for guarded, resident GMA shapes.
 * No GX command record/replay. The first pass keeps the original material
 * setters and uses their final inputs as the ownership boundary. */
extern const void *g_smbita_native_shape __attribute__((weak));

enum { NATIVE_PACKET_COUNT=1024, NATIVE_PACKET_STAGES=3, NATIVE_FRAGMENT_WORDS=96 };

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

static NativeDrawPacket *native_packet_slot(const GxDrawCall *d, unsigned render)
{
    const GxDrawConsts *c = d->dc;
    const GxTevConsts *t = d->tc;
    uintptr_t va = (uintptr_t)d->verts, base = (uintptr_t)gxm.static_vbo.ptr;
    if (!native_packets_enabled || !&g_smbita_native_shape || !g_smbita_native_shape ||
        !base || va < base || va-base >= gxm.static_vbo_pos || d->rects ||
        !c->mode[0] || c->mode[1] || !gxm.depth_upd || t->misc[1] || t->misc[0] < 1 || t->misc[0] > NATIVE_PACKET_STAGES ||
        diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode != DIAG_OFF && diagnostic.mode != DIAG_NO_MENU_DIM) ||
        (render != STAGE_RENDER_NORMAL && render != STAGE_RENDER_SAFE_ALPHA) ||
        (!alpha_audit.captured && alpha_audit.stage_frames == 90 && stage_probe.in_stage1))
        return NULL;

    /* Geometry and pipeline owners choose the slot. Full inputs are compared
     * on a candidate hit. Collisions can only cut the hit rate. */
    uintptr_t slot = ((va-base)/64u) ^ ((uintptr_t)g_smbita_native_shape>>5);
    slot ^= slot>>10;
    return &native_packets[slot & (NATIVE_PACKET_COUNT-1u)];
}

static int native_packet_match(const NativeDrawPacket *p, const GxDrawCall *d, unsigned render)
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

static void native_packet_save(NativeDrawPacket *p, const GxDrawCall *d, unsigned render,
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

static void native_packet_fragment_update(NativeDrawPacket *p, const GxDrawConsts *c,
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
