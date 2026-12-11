/* Gear experiment. The game thread owns GXM, programs, resources and submission
 * order. The worker sees immutable shader inputs and prepares ordinary CPU RAM.
 * Depth, viewport, texture edits and the end of the model are queue boundaries. */
#include <stdatomic.h>

enum { GEAR_BATCH=32, GEAR_PROGRAMS=192, GEAR_HINTS=512, GEAR_WORDS=384 };
enum { GEAR_FREE, GEAR_READY, GEAR_BUSY, GEAR_DONE };

typedef struct {
    GxVertKey vertex;
    GxFragKey fragment;
    unsigned blend, vbytes, fbytes;
    VertEntry *ve;
    FragEntry *fe;
    SceGxmFragmentProgram *fp;
} GearProgram;

typedef struct {
    atomic_int state;
    GxDrawCall draw;
    GxDrawConsts dc;
    GxTevConsts tc;
    int safe_alpha, vertex_one, depth_write, blend_type, src, dst, op, cull;
    unsigned blend, bound, opaque;
    SceGxmBlendInfo blend_info;
    uint8_t minimum[8];
    float dimensions[8][2];
    GxmTexture *texture[8];
    const GearProgram *hint;
    GxVertKey vertex;
    GxFragKey fragment;
    unsigned alpha_pass, strategy, blend_pass;
    float vb[GEAR_WORDS], fb[GEAR_WORDS];
    int on_worker;
} GearCommand;

static struct {
    GearCommand *commands;
    GearProgram *programs;
    const GearProgram *hint[GEAR_HINTS];
    signed char checked[GEAR_PROGRAMS]; /* Only the GXM owner reads or writes this table. */
    unsigned count, program_count;
    unsigned draws, worker_draws, hinted, vblobs, fblobs, batches, checked_ok, mismatches;
    uint64_t issue_us, wait_us;
    SceUID worker, wake, done;
    atomic_int stop;
} gear = {.worker=-1,.wake=-1,.done=-1};

/* Only copy a contiguous SDK-validated prefix. Leave holes, half uniforms
 * and any tail the shader ABI reserves to the original upload path. */
static unsigned gear_dense_bytes(const UniformPlan *plan, const SceGxmProgram *prog) {
    unsigned words=sceGxmProgramGetDefaultUniformBufferSize(prog) / sizeof(float), end=0;
    unsigned char used[GEAR_WORDS]={0};
    for (unsigned i=0;i<plan->count;++i) {
        const UniformCopy *copy=plan->copy+i;
        unsigned at=copy->destination_offset/4u, last=at+copy->count;
        if (!copy->fast || copy->destination_offset%4 || last>words || last>GEAR_WORDS) return 0;
        if (copy->source>UNIFORM_ALPHA_THRESHOLD ||
            (copy->source==UNIFORM_TEXTURE_SIZE && copy->source_offset>=8) ||
            (copy->source>=UNIFORM_ALPHA_REFS && copy->count>2)) return 0;
        memset(used+at,1,copy->count);
        if (last>end) end=last;
    }
    return memchr(used,0,end) ? 0 : end*4u;
}

static void gear_encode(const UniformPlan *plan,const GearCommand *p,float *blob) {
    for (unsigned i=0;i<plan->count;++i) {
        const UniformCopy *c=plan->copy+i;
        const void *src;
        float pair[2]={0};
        switch (c->source) {
        case UNIFORM_DRAW: src=(const char *)&p->dc+c->source_offset; break;
        case UNIFORM_TEV: src=(const char *)&p->tc+c->source_offset; break;
        case UNIFORM_ALPHA_REFS:
            pair[0]=p->dc.acmp[3]&255; pair[1]=(p->dc.acmp[3]>>8)&255; src=pair; break;
        case UNIFORM_ALPHA_THRESHOLD: pair[0]=smbita_gx_alpha_threshold(&p->dc); src=pair; break;
        default: src=p->dimensions[c->source_offset]; break;
        }
        memcpy((char *)blob+c->destination_offset,src,c->count*sizeof(float));
    }
}

static void gear_prepare(GearCommand *p) {
    p->alpha_pass=p->blend_pass=0;
    p->strategy=SMBITA_ALPHA_STANDARD;
    if (p->safe_alpha) {
        SmbitaAlphaProof proof;
        unsigned props=smbita_gx_alpha_properties_vertices(&p->draw,p->bound,p->opaque,
                                                            p->minimum,p->vertex_one,&proof);
        p->alpha_pass=!!(props & SMBITA_GX_ALPHA_PASSES);
        if (!p->alpha_pass && smbita_gx_alpha_fast_test(&p->dc,NULL)) {
            if (smbita_gx_alpha_blend_zero(&p->dc,p->depth_write,p->blend_type,p->src,p->dst,p->op))
                p->strategy=SMBITA_ALPHA_BLEND_ZERO;
            else if (smbita_gx_alpha_blend_white(&p->dc,p->depth_write,p->blend_type,p->src,p->dst,p->op))
                p->strategy=SMBITA_ALPHA_BLEND_WHITE;
            else p->strategy=SMBITA_ALPHA_THRESHOLD;
        }
        p->blend_pass=(props & SMBITA_GX_ALPHA_OPAQUE) && p->blend_type==GX_BM_BLEND &&
            p->src==GX_BL_SRCALPHA && p->dst==GX_BL_INVSRCALPHA && !p->op;
        if (p->blend_pass) p->blend=0;
    }
    uint8_t mask=smbita_cg_make_frag_key(&p->draw,&p->fragment);
    p->fragment.st[0].alpha_strategy=p->strategy;
    p->fragment.st[1].alpha_strategy=0;
    if (p->alpha_pass) {
        p->fragment.acmp0=p->fragment.acmp1=GX_ALWAYS;
        p->fragment.acmp_op=0;
    }
    smbita_cg_make_vert_key(&p->draw,mask,&p->vertex);
    const GearProgram *hint=p->hint;
    if (hint && hint->blend==p->blend && !memcmp(&hint->vertex,&p->vertex,sizeof p->vertex) &&
        !memcmp(&hint->fragment,&p->fragment,sizeof p->fragment)) {
        if (hint->vbytes) gear_encode(&hint->ve->uniforms,p,p->vb);
        if (hint->fbytes) gear_encode(&hint->fe->uniforms,p,p->fb);
    } else p->hint=NULL;
}

static int gear_claim(GearCommand *p,int worker) {
    int expected=GEAR_READY;
    if (!atomic_compare_exchange_strong(&p->state,&expected,GEAR_BUSY)) return 0;
    gear_prepare(p);
    p->on_worker=worker;
    atomic_store_explicit(&p->state,GEAR_DONE,memory_order_release);
    return 1;
}

static int gear_thread(SceSize bytes,void *arg) {
    (void)bytes; (void)arg;
    while (sceKernelWaitSema(gear.wake,1,NULL)>=0 && !atomic_load(&gear.stop)) {
        for (unsigned i=0;i<GEAR_BATCH;++i) {
            if (atomic_load_explicit(&gear.commands[i].state,memory_order_acquire)==GEAR_READY &&
                gear_claim(gear.commands+i,1)) sceKernelSignalSema(gear.done,1);
        }
    }
    return 0;
}

static int gear_start_worker(void) {
    if (gear.worker>=0) return 1;
    gear.wake=sceKernelCreateSema("SMBITA packet work",0,0,1,NULL);
    gear.done=sceKernelCreateSema("SMBITA packet ready",0,0,1,NULL);
    if (gear.wake>=0 && gear.done>=0)
        gear.worker=sceKernelCreateThread("SMBITA material prepare",gear_thread,0x78,32768,0,0,NULL);
    if (gear.worker>=0 && sceKernelStartThread(gear.worker,0,NULL)>=0) return 1;
    if (gear.worker>=0) sceKernelDeleteThread(gear.worker);
    if (gear.wake>=0) sceKernelDeleteSema(gear.wake);
    if (gear.done>=0) sceKernelDeleteSema(gear.done);
    gear.worker=gear.wake=gear.done=-1;
    return 0;
}

int smbita_gear_begin(void) {
    if (gear_sequence && gear_scope && !gear_accept) { gear_accept=1; return 1; }
    if (!smbita_gear_packet_mode || gear_scope || !gxm.ready || shared_vertex_enabled ||
        shared_fragment_enabled || diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (diagnostic.mode!=DIAG_OFF && diagnostic.mode!=DIAG_NO_MENU_DIM) ||
        stage_probe.active || native_packets_enabled || background.active || rigid_audit_active) return 0;
    if (!gear.commands) {
        gear.commands=calloc(GEAR_BATCH,sizeof *gear.commands);
        gear.programs=calloc(GEAR_PROGRAMS,sizeof *gear.programs);
        if (!gear.commands || !gear.programs) {
            free(gear.commands); free(gear.programs);
            gear.commands=NULL; gear.programs=NULL;
            smbita_gear_packet_mode=0;
            return 0;
        }
        for (unsigned i=0;i<GEAR_BATCH;++i) atomic_init(&gear.commands[i].state,GEAR_FREE);
    }
    if (smbita_gear_packet_mode>=2 && !gear_start_worker()) return 0;
    render_end_frame();
    flush_batch();
    gear_scope=gear_accept=1;
    return 1;
}

static unsigned gear_hint_slot(const void *v) {
    return (((uintptr_t)v-(uintptr_t)gxm.static_vbo.ptr)>>6)%GEAR_HINTS;
}

static int gear_enqueue(const GxDrawCall *d,unsigned render) {
    uintptr_t base=(uintptr_t)gxm.static_vbo.ptr, address=(uintptr_t)d->verts;
    if ((render!=STAGE_RENDER_NORMAL && render!=STAGE_RENDER_SAFE_ALPHA) || !d->dc->mode[0] ||
        d->dc->mode[1] || d->rects || address<base || address-base>=gxm.static_vbo_pos ||
        (size_t)d->nverts*64u>gxm.static_vbo_pos-(address-base)) return 0;
    flush_batch();
    if (gear.count==GEAR_BATCH) gear_drain();
    GearCommand *p=gear.commands+gear.count++;
    p->dc=*d->dc; p->tc=*d->tc; p->draw=*d;
    p->draw.dc=&p->dc; p->draw.tc=&p->tc;
    p->safe_alpha=render==STAGE_RENDER_SAFE_ALPHA;
    p->vertex_one=!p->tc.chan[1][0] && p->tc.chan[1][1] && static_vertex_alpha_one(d);
    p->depth_write=gxm.depth_upd;
    p->blend_type=gxm.blend_type; p->src=gxm.blend_src; p->dst=gxm.blend_dst; p->op=gxm.blend_op;
    p->blend=gxm.blend_key; p->blend_info=gxm.blend_info; p->cull=gxm.cull_mode;
    p->opaque=p->bound=0;
    for (unsigned i=0;i<8;++i) {
        GxmTexture *tex=gxm.bound[i];
        p->texture[i]=tex;
        p->dimensions[i][0]=tex ? tex->w : 1;
        p->dimensions[i][1]=tex ? tex->h : 1;
        p->minimum[i]=0;
        if (tex && ((unsigned)p->dc.tg2[1] & (1u<<i))) {
            p->bound|=1u<<i;
            p->minimum[i]=tex->min_alpha;
            if (tex->fmt==SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB) p->opaque|=1u<<i;
        }
    }
    p->hint=gear.hint[gear_hint_slot(d->verts)];
    atomic_store_explicit(&p->state,GEAR_READY,memory_order_release);
    if (smbita_gear_packet_mode>=2 && gear.count%4u==1u) sceKernelSignalSema(gear.wake,1);
    return 1;
}

static void gear_issue(const GearCommand *p) {
    VertEntry *ve;
    FragEntry *fe;
    SceGxmFragmentProgram *fp;
    unsigned vb=0,fb=0;
    const GearProgram *program=p->hint;
    if (program) {
        ve=program->ve; fe=program->fe; fp=program->fp;
        vb=program->vbytes; fb=program->fbytes;
        signed char *checked=gear.checked+(program-gear.programs);
        if (!*checked && (vb || fb)) {
            float reference[GEAR_WORDS];
            int equal=1;
            if (vb) {
                uniform_plan_upload(&ve->uniforms,reference,&p->dc,&p->tc,p->texture);
                equal=!memcmp(reference,p->vb,vb);
            }
            if (fb && equal) {
                uniform_plan_upload(&fe->uniforms,reference,&p->dc,&p->tc,p->texture);
                equal=!memcmp(reference,p->fb,fb);
            }
            *checked=equal ? 1 : -1;
            if (equal) ++gear.checked_ok;
            else ++gear.mismatches;
        }
        if (*checked<0) vb=fb=0;
        ++gear.hinted;
    } else {
        ve=get_vert_prog(&p->vertex); fe=get_frag_prog(&p->fragment);
        if (!ve || !fe) return;
        fp=get_blended_frag_state(fe,ve,p->blend,&p->blend_info);
        if (!fp) return;
        for (unsigned i=0;i<gear.program_count;++i) {
            const GearProgram *g=gear.programs+i;
            if (g->ve==ve && g->fe==fe && g->fp==fp && g->blend==p->blend &&
                !memcmp(&g->vertex,&p->vertex,sizeof p->vertex) &&
                !memcmp(&g->fragment,&p->fragment,sizeof p->fragment)) { program=g; break; }
        }
        if (!program && gear.program_count<GEAR_PROGRAMS) {
            GearProgram *g=gear.programs+gear.program_count++;
            *g=(GearProgram){.vertex=p->vertex,.fragment=p->fragment,.blend=p->blend,
                .ve=ve,.fe=fe,.fp=fp,.vbytes=gear_dense_bytes(&ve->uniforms,ve->prog),
                .fbytes=gear_dense_bytes(&fe->uniforms,fe->prog)};
            program=g;
        }
        gear.hint[gear_hint_slot(p->draw.verts)]=program;
    }
    if (p->safe_alpha) {
        ++safe_scene_draws;
        stage_probe.alpha_elided+=p->alpha_pass || p->strategy>=SMBITA_ALPHA_BLEND_ZERO;
        stage_probe.alpha_kept+=!p->alpha_pass && p->strategy<SMBITA_ALPHA_BLEND_ZERO;
        stage_probe.alpha_zero+=p->strategy==SMBITA_ALPHA_BLEND_ZERO;
        stage_probe.alpha_white+=p->strategy==SMBITA_ALPHA_BLEND_WHITE;
        stage_probe.alpha_fast+=p->strategy==SMBITA_ALPHA_THRESHOLD;
        stage_probe.blend_elided+=p->blend_pass;
    }
    ++gear.draws; gear.worker_draws+=p->on_worker; gear.vblobs+=!!vb; gear.fblobs+=!!fb;
    gxm.cur_fverts+=p->draw.nverts;
    ++gxm.prof_static_hits; gxm.prof_static_vertices+=p->draw.nverts;
    submit_draw_with_blob(ve,fe,fp,&p->dc,&p->tc,(GxmTexture *const *)p->texture,
        p->draw.prim,p->draw.no_cull,p->draw.verts,NULL,p->draw.nverts,(UniformTags){0},
        p->fb,fb,p->vb,vb);
}

static void gear_drain(void) {
    if (!gear.count) return;
    int restore=gxm.cull_mode;
    ++gear.batches;
    for (unsigned i=0;i<gear.count;++i) {
        GearCommand *p=gear.commands+i;
        if (!gear_claim(p,0) && atomic_load_explicit(&p->state,memory_order_acquire)!=GEAR_DONE) {
            uint64_t start=sceKernelGetSystemTimeWide();
            while (atomic_load_explicit(&p->state,memory_order_acquire)!=GEAR_DONE)
                sceKernelWaitSema(gear.done,1,NULL);
            gear.wait_us+=sceKernelGetSystemTimeWide()-start;
        }
        if (gxm.cull_mode!=p->cull) { gxm.cull_mode=p->cull; apply_depth_cull(); }
        uint64_t start=g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
        gear_issue(p);
        if (start) gear.issue_us+=sceKernelGetSystemTimeWide()-start;
        atomic_store(&p->state,GEAR_FREE);
    }
    if (gxm.cull_mode!=restore) { gxm.cull_mode=restore; apply_depth_cull(); }
    gear.count=0;
}

void smbita_gear_end(void) {
    render_end_frame();
    flush_batch();
    gear_accept=0;
    if (gear_sequence) return;
    gear_drain();
    gear_scope=0;
}

int smbita_gear_sequence_begin(void) {
    if (smbita_gear_packet_mode!=3 || gear_sequence || gear_scope) return 0;
    gear_sequence=1;
    return 1;
}

void smbita_gear_boundary(void) {
    if (!gear_scope) return;
    gear_drain();
    gear_accept=gear_scope=0;
}

void smbita_gear_sequence_end(void) {
    smbita_gear_boundary();
    gear_sequence=0;
}

static void gear_report(void) {
    if (!gear.draws) return;
    char line[224];
    int n=snprintf(line,sizeof line,"GXM gear frame=%u mode=%d draws=%u worker=%u programs=%u vertex_blobs=%u fragment_blobs=%u batches=%u checked=%u mismatches=%u wait_us=%llu sampled_issue_us=%llu",
        gxm.prof_frames,smbita_gear_packet_mode,gear.draws,gear.worker_draws,gear.hinted,
        gear.vblobs,gear.fblobs,gear.batches,gear.checked_ok,gear.mismatches,
        (unsigned long long)gear.wait_us,(unsigned long long)gear.issue_us);
    if (n>0 && (size_t)n<sizeof line) smbita_frame_log_submit(line,n);
    gear.draws=gear.worker_draws=gear.hinted=gear.vblobs=gear.fblobs=gear.batches=0;
    gear.wait_us=gear.issue_us=0;
}

static void gear_shutdown(void) {
    gear_drain();
    if (gear.worker>=0) {
        atomic_store(&gear.stop,1);
        sceKernelSignalSema(gear.wake,1);
        sceKernelWaitThreadEnd(gear.worker,NULL,NULL);
        sceKernelDeleteThread(gear.worker);
        sceKernelDeleteSema(gear.wake);
        sceKernelDeleteSema(gear.done);
        gear.worker=gear.wake=gear.done=-1;
    }
    gear.program_count=0;
    free(gear.commands); free(gear.programs);
    gear.commands=NULL; gear.programs=NULL;
    memset(gear.hint,0,sizeof gear.hint);
    memset(gear.checked,0,sizeof gear.checked);
    gear.checked_ok=gear.mismatches=0;
    atomic_store(&gear.stop,0);
    gear_sequence=gear_accept=gear_scope=smbita_gear_packet_mode=0;
}
