#include "gxm_internal.h"

unsigned uniform_fast_uploads, uniform_api_uploads;

static void uniform_plan_add_sized(UniformPlan *plan, const SceGxmProgram *program,
                             const SceGxmProgramParameter *parameter,
                             unsigned source, unsigned offset, unsigned count, unsigned words) {
    if (!parameter || !count) return;
    if (plan->count >= UNIFORM_PLAN_CAP) abort(); /* Fixed generated ABI. */
    UniformCopy *c = &plan->copy[plan->count++];
    c->parameter = parameter; c->source = source; c->source_offset = offset;
    c->count = count; c->fast = 0;
    unsigned index = sceGxmProgramParameterGetResourceIndex(parameter);
    if (sceGxmProgramParameterGetType(parameter) != SCE_GXM_PARAMETER_TYPE_F32 ||
        words > 16384u || index > words || count > words - index ||
        count > 32u || index * 4u > 65535u) return;
    size_t bytes = (size_t)words * 4u;
    unsigned char *actual = malloc(bytes + 64u), *expected = malloc(bytes + 64u);
    if (!actual || !expected) { free(actual); free(expected); return; }
    /* Two distinct probes catch padding, array strides and transformations.
     * Uniform APIs are CPU operations; no scene or framebuffer is involved. */
    int valid = 1;
    for (unsigned probe = 0; probe < 2; ++probe) {
        float values[32];
        for (unsigned i = 0; i < count; ++i)
            values[i] = (float)(i + 1u) * (probe ? -0.03125f : 1.125f);
        memset(actual, 0xA5, bytes + 64u); memset(expected, 0xA5, bytes + 64u);
        memcpy(expected + index * 4u, values, count * 4u);
        if (sceGxmSetUniformDataF(actual, parameter, 0, count, values) < 0 ||
            memcmp(actual, expected, bytes + 64u)) { valid = 0; break; }
    }
    free(actual); free(expected);
    c->destination_offset = index * 4u;
    c->fast = valid;
}

static void uniform_plan_add(UniformPlan *plan,const SceGxmProgram *program,
        const SceGxmProgramParameter *parameter,unsigned source,unsigned offset,unsigned count) {
    uniform_plan_add_sized(plan,program,parameter,source,offset,count,
        sceGxmProgramGetDefaultUniformBufferSize(program) / sizeof(float));
}

/* Build once from SDK-validated writes. Merge only consecutive copies with
 * identical owner and adjacent source/destination bytes, preserving all gaps,
 * half/strided fallbacks and write order. No per-draw state comparison. */
static void uniform_plan_compact(UniformPlan *plan) {
    unsigned count=0;
    for(unsigned i=0;i<plan->count;++i) {
        UniformCopy next=plan->copy[i];
        if(count && next.fast && next.source<=UNIFORM_TEV) {
            UniformCopy *previous=plan->copy+count-1;
            unsigned bytes=(unsigned)previous->count*sizeof(float);
            if(previous->fast && previous->source==next.source &&
               previous->source_offset+bytes==next.source_offset &&
               previous->destination_offset+bytes==next.destination_offset &&
               (unsigned)previous->count+next.count<=65535u) {
                previous->count+=next.count;continue;
            }
        }
        plan->copy[count++]=next;
    }
    plan->count=count;
}

/* Constant-sized copies let the ARM compiler write common GX uniforms inline.
 * Keep SDK-validated offsets and exact bit patterns, including float pairs. */
static inline void uniform_copy_f32(void *dest, const float *source, unsigned count) {
    switch (count) {
    case 2: memcpy(dest, source, 2 * sizeof(float)); break;
    case 4: memcpy(dest, source, 4 * sizeof(float)); break;
    case 16: memcpy(dest, source, 16 * sizeof(float)); break;
    default: memcpy(dest, source, count * sizeof(float)); break;
    }
}

void uniform_plan_upload(const UniformPlan *plan, void *buffer,
                                const GxDrawConsts *draw, const GxTevConsts *tev,
                                GxmTexture *const textures[8]) {
    for (unsigned i = 0; i < plan->count; ++i) {
        const UniformCopy *c = plan->copy + i;
        const float *value;
        float temporary[2];
        switch (c->source) {
        case UNIFORM_DRAW: value = (const float *)((const char *)draw + c->source_offset); break;
        case UNIFORM_TEV: value = (const float *)((const char *)tev + c->source_offset); break;
        case UNIFORM_ALPHA_REFS:
            temporary[0] = (float)(draw->acmp[3] & 255);
            temporary[1] = (float)((draw->acmp[3] >> 8) & 255);
            value = temporary; break;
        case UNIFORM_ALPHA_THRESHOLD:
            temporary[0]=smbita_gx_alpha_threshold(draw); temporary[1]=0;
            value=temporary; break;
        default: {
            const GxmTexture *tex = textures[c->source_offset];
            temporary[0] = tex ? (float)tex->w : 1.0f;
            temporary[1] = tex ? (float)tex->h : 1.0f;
            value = temporary; break;
        }
        }
        if (c->fast) {
            uniform_copy_f32((char *)buffer + c->destination_offset, value, c->count);
            ++uniform_fast_uploads;
        } else {
            sceGxmSetUniformDataF(buffer, c->parameter, 0, c->count, value);
            ++uniform_api_uploads;
        }
    }
}

void vertex_uniform_plan(VertEntry *e) {
    UniformPlan *p = &e->uniforms;
#define DRAW(field, param, n) uniform_plan_add(p,e->prog,e->param,UNIFORM_DRAW,offsetof(GxDrawConsts,field),n)
#define TEV(field, param, n) uniform_plan_add(p,e->prog,e->param,UNIFORM_TEV,offsetof(GxTevConsts,field),n)
    if(!(e->key.depth_clamp & SMBITA_VERTEX_SHARED)) DRAW(proj,u_proj,16);
    DRAW(mv,u_mv,16); DRAW(nrm,u_nrm,16);
    for (unsigned i = 0; i < 8; ++i) {
        DRAW(texmtx[i],u_texmtx[i],16); TEV(tg_post[i],u_post[i],16);
    }
    TEV(mat,u_mat,4); TEV(amb,u_amb,4);
    if(!(e->key.depth_clamp & SMBITA_VERTEX_SHARED)) {
        TEV(lpos,u_lpos,e->n_lpos); TEV(ldir,u_ldir,e->n_ldir);
        TEV(lcos,u_lcos,e->n_lcos); TEV(ldist,u_ldist,e->n_ldist); TEV(lcol,u_lcol,e->n_lcol);
    }
#undef DRAW
#undef TEV
    uniform_plan_compact(p);
}

void fragment_uniform_plan(FragEntry *e) {
    UniformPlan *p = &e->uniforms;
#define DRAW(field, param, n) uniform_plan_add(p,e->prog,e->param,UNIFORM_DRAW,offsetof(GxDrawConsts,field),n)
#define TEV(field, param, n) uniform_plan_add(p,e->prog,e->param,UNIFORM_TEV,offsetof(GxTevConsts,field),n)
    DRAW(tev_c0,u_tev_c0,4); DRAW(tev_c1,u_tev_c1,4); DRAW(efb_scale,u_efb_scale,2);
    uniform_plan_add(p,e->prog,e->u_acmp_ref,
        e->key.st[0].alpha_strategy ? UNIFORM_ALPHA_THRESHOLD : UNIFORM_ALPHA_REFS,0,2);
    TEV(reg,u_reg,e->n_reg); TEV(konst,u_konst,e->n_konst); TEV(imtx,u_imtx,e->n_imtx);
    if(!e->key.st[1].alpha_strategy) {DRAW(fog,u_fog,4); DRAW(fog_color,u_fog_color,4);}
    for (unsigned i = 0; i < 8; ++i)
        uniform_plan_add(p,e->prog,e->u_texsize[i],UNIFORM_TEXTURE_SIZE,i,2);
#undef DRAW
#undef TEV
    uniform_plan_compact(p);
}

/* Slot 1 snapshots are immutable until this ring slot's GPU completion word.
 * Cache only owner-provided mutation serials. Foreign draws always get fresh
 * storage; no full-state hash or comparison is performed on the draw path. */
/* Keep warmed fragment programs: moving two fog vectors is not worth
 * invalidating their cache and introducing new gameplay-time compiles.
 * The checked shared-fog implementation remains available for a later bank. */
/* Quarantined after the physical Vita system crash on 2026-12-09.
 * Successful compilation/reflection did not establish safe GPU execution. */
int shared_vertex_enabled=0,shared_fragment_enabled=0;
unsigned shared_uploads,shared_reused,shared_bytes;

static const SceGxmProgramParameter *shared_parameter(const SceGxmProgram *program,const char *name) {
    const SceGxmProgramParameter *p=sceGxmProgramFindParameterByName(program,name);
    if(p) return p;
    size_t length=strlen(name);
    for(unsigned i=0;i<sceGxmProgramGetParameterCount(program);++i) {
        p=sceGxmProgramGetParameter(program,i);
        const char *full=sceGxmProgramParameterGetName(p);size_t n=strlen(full);
        if(n>=3 && !strcmp(full+n-3,"[0]")) n-=3;
        if(n>length && full[n-length-1]=='.' && !strncmp(full+n-length,name,length)) return p;
    }
    return NULL;
}

int shared_plan(SceGxmProgram *program,SharedUniforms *out,int fragment) {
    static const char *const vertex_names[]={"u_proj","u_lpos","u_ldir","u_lcos","u_ldist","u_lcol"};
    static const unsigned vertex_offsets[]={offsetof(GxDrawConsts,proj),offsetof(GxTevConsts,lpos),
        offsetof(GxTevConsts,ldir),offsetof(GxTevConsts,lcos),offsetof(GxTevConsts,ldist),offsetof(GxTevConsts,lcol)};
    const SceGxmProgramParameter *params[6]={0};unsigned counts[6]={0},words=0;
    unsigned n=fragment?2u:6u;
    int has_block=0;
    for(unsigned i=0;i<sceGxmProgramGetParameterCount(program);++i) {
        const SceGxmProgramParameter *p=sceGxmProgramGetParameter(program,i);
        if(sceGxmProgramParameterGetCategory(p)==SCE_GXM_PARAMETER_CATEGORY_UNIFORM_BUFFER &&
           sceGxmProgramParameterGetResourceIndex(p)==1) has_block=1;
    }
    if(!has_block) return 0;
    for(unsigned i=0;i<n;++i) {
        params[i]=shared_parameter(program,fragment?(i?"u_fog_color":"u_fog"):vertex_names[i]);
        if(!params[i]) {if(i==0 || fragment) return 0;continue;}
        if(sceGxmProgramParameterGetContainerIndex(params[i])!=1 ||
           sceGxmProgramParameterGetType(params[i])!=SCE_GXM_PARAMETER_TYPE_F32) return 0;
        counts[i]=fragment?4u:(i?param_floats(params[i],32u):16u);
        unsigned offset=sceGxmProgramParameterGetResourceIndex(params[i]);
        if(offset>4096 || counts[i]>4096-offset) return 0;
        if(offset+counts[i]>words) words=offset+counts[i];
    }
    memset(out,0,sizeof *out);out->words=(words+3u)&~3u;
    if(!out->words) return 0;
    for(unsigned i=0;i<n;++i) if(params[i] && counts[i]) {
        unsigned source=fragment || i==0 ? UNIFORM_DRAW:UNIFORM_TEV;
        unsigned offset=fragment?(i?offsetof(GxDrawConsts,fog_color):offsetof(GxDrawConsts,fog)):vertex_offsets[i];
        uniform_plan_add_sized(&out->plan,program,params[i],source,offset,counts[i],out->words);
        if(!out->plan.copy[out->plan.count-1].fast) return 0;
    }
    /* Unknown live members must not silently consume uninitialised storage.
     * Only absent/optimised-out light arrays may be omitted. */
    for(unsigned i=0;i<sceGxmProgramGetParameterCount(program);++i) {
        const SceGxmProgramParameter *p=sceGxmProgramGetParameter(program,i);
        if(sceGxmProgramParameterGetCategory(p)!=SCE_GXM_PARAMETER_CATEGORY_UNIFORM ||
           sceGxmProgramParameterGetContainerIndex(p)!=1) continue;
        int known=0;for(unsigned j=0;j<n;++j) known|=p==params[j];
        if(!known) return 0;
    }
    return 1;
}

void shared_dump_layout(const SceGxmProgram *program) {
    if(!program || !gxm.report) return;
    for(unsigned i=0;i<sceGxmProgramGetParameterCount(program);++i) {
        const SceGxmProgramParameter *p=sceGxmProgramGetParameter(program,i);
        fprintf(gxm.report,"GXM shared ABI category=%u container=%u index=%u type=%u count=%u name=%s\n",
            (unsigned)sceGxmProgramParameterGetCategory(p),(unsigned)sceGxmProgramParameterGetContainerIndex(p),
            (unsigned)sceGxmProgramParameterGetResourceIndex(p),(unsigned)sceGxmProgramParameterGetType(p),
            (unsigned)param_floats(p,4096),sceGxmProgramParameterGetName(p));
    }
}


int shared_init(FILE *log) {
    if(!shared_vertex_enabled && !shared_fragment_enabled) {
        fputs("GXM shared slots withdrawn; driver-managed default uniforms only\n",log);return 0;
    }
    for(unsigned i=0;i<DYN_RING_SLOTS;++i) if(!gpu_alloc(&gxm.shared_pool[i],
        SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,SHARED_POOL_BYTES,0)) {
        for(unsigned j=0;j<DYN_RING_SLOTS;++j) gpu_free(&gxm.shared_pool[j]);
        shared_vertex_enabled=shared_fragment_enabled=0;
        fputs("GXM shared uniform pools unavailable; default uniforms retained\n",log);return 0;
    }
    fputs("GXM shared uniforms: 3 immutable 1 MiB pools; slot 1 layout checked per program\n",log);
    return 1;
}
