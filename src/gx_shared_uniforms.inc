/* Slot 1 snapshots are immutable until this ring slot's GPU completion word.
 * Cache only owner-provided mutation serials. Foreign draws always get fresh
 * storage; no full-state hash or comparison is performed on the draw path. */
#define SHARED_POOL_BYTES (1024u*1024u)
/* Keep warmed fragment programs: moving two fog vectors is not worth
 * invalidating their cache and introducing new gameplay-time compiles.
 * The checked shared-fog implementation remains available for a later bank. */
/* Quarantined after the physical Vita system crash on 2026-12-09.
 * Successful compilation/reflection did not establish safe GPU execution. */
static int shared_vertex_enabled=0,shared_fragment_enabled=0;
static unsigned shared_uploads,shared_reused,shared_bytes;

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

static int shared_plan(SceGxmProgram *program,SharedUniforms *out,int fragment) {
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

static void shared_dump_layout(const SceGxmProgram *program) {
    if(!program || !gxm.report) return;
    for(unsigned i=0;i<sceGxmProgramGetParameterCount(program);++i) {
        const SceGxmProgramParameter *p=sceGxmProgramGetParameter(program,i);
        fprintf(gxm.report,"GXM shared ABI category=%u container=%u index=%u type=%u count=%u name=%s\n",
            (unsigned)sceGxmProgramParameterGetCategory(p),(unsigned)sceGxmProgramParameterGetContainerIndex(p),
            (unsigned)sceGxmProgramParameterGetResourceIndex(p),(unsigned)sceGxmProgramParameterGetType(p),
            (unsigned)param_floats(p,4096),sceGxmProgramParameterGetName(p));
    }
}

static void *shared_buffer(SharedUniforms *cache,unsigned a,unsigned b,
                           const GxDrawConsts *draw,const GxTevConsts *tev,GxmTexture *const textures[8]) {
    if(a && cache->buffer && cache->frame==gxm.prof_frames && cache->a==a && cache->b==b) {
        ++shared_reused;return cache->buffer;
    }
    size_t bytes=(size_t)cache->words*4u;
    unsigned slot=gxm.ring_slot,offset=(gxm.shared_cursor[slot]+15u)&~15u;
    void *buffer=NULL;
    if(bytes<=SHARED_POOL_BYTES-offset) {
        buffer=(uint8_t *)gxm.shared_pool[slot].ptr+offset;
        gxm.shared_cursor[slot]=offset+(unsigned)bytes;
    } else {
        OverflowVertices *extra=calloc(1,sizeof *extra);
        if(!extra || !gpu_alloc(&extra->memory,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,bytes,0)) {
            free(extra);gxm_fail("shared uniform overflow",-1);return NULL;
        }
        extra->next=gxm.overflow[slot];gxm.overflow[slot]=extra;buffer=extra->memory.ptr;
    }
    uniform_plan_upload(&cache->plan,buffer,draw,tev,textures);
    cache->frame=gxm.prof_frames;cache->a=a;cache->b=b;cache->buffer=buffer;
    ++shared_uploads;shared_bytes+=(unsigned)bytes;
    return buffer;
}

static int shared_init(FILE *log) {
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
