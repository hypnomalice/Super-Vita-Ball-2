#!/usr/bin/env python3
"""Offline semantic checks for material replay, uniform reuse and batching.

Compiles the actual adapted material functions and native batching functions
with recording API stubs. Does not emulate a GPU or claim hardware timings.
"""
import argparse
import subprocess
from pathlib import Path

from adapt_material_cache import CALLS, adapt

ROOT = Path(__file__).resolve().parents[1]


def compile_run(folder, name, source, extra=()):
    path = folder / (name + '.c')
    path.write_text(source)
    executable = folder / name
    subprocess.run(['cc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra',
                    '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter',
                    '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie',
                    '-I', str(ROOT / 'src'), str(path), *map(str, extra), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)


def check_material(folder, upstream,native=False):
    text = (upstream / 'src/game/shim/avdisp_shim.c').read_text()
    if native:
        from adapt_native_materials import adapt_avdisp
        text=adapt_avdisp(text)
    start = text.index('static void tev_stage_simple(')
    end_marker = '/* Material setup shared by the static and deformable shape paths:'
    end = text.index(end_marker)
    selected = text[start:end] + end_marker + ' */\nvoid bind_test(void) { build_tev_material(model, shape); }'
    selected = adapt(selected)
    # The final dummy bind exists only to satisfy the adapter boundary check.
    selected = selected[:selected.index(end_marker)]
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef struct { u8 r,g,b,a; } GXColor;
typedef struct { unsigned char image[32]; } GXTexObj;
struct GMAModel { u32 magic, flags; unsigned char rest[54]; uint16_t tevLayerCount; };
struct GMAShape {
    u32 flags; GXColor materialColor, ambientColor, specularColor;
    u8 unused, alpha, tevLayerCount, dispListFlags, unk14, unk15;
    uint16_t tevLayerIdxs[3]; u32 vtxAttrs;
};
struct GMATevLayer {
    u32 flags; uint16_t texIndex; int8_t lodBias; u8 maxAniso;
    GXTexObj *texObj; u8 fillerC[4], blendMode[4]; void *imageData; u8 rest[8];
};
struct TevStageInfo {
    int tevStage, texCoordId, texMtxId, texMapId, tevIndStage, postTexMtxId;
    u32 unk18; int unk1C; u32 unk20; int texCoordId2, texMapId2;
};
struct BallEnvShape;
struct BallEnvArg { u32 unk0; struct BallEnvShape *shape; void *unk8; struct TevStageInfo tev; };
#define SHAPE_FLAG_SIMPLE_MATERIAL (1u << 7)
#define SHAPE_FLAG_VERT_COLORS (1u << 8)
#define TEV_LAYER_VIEW_SPECULAR (1u << 0)
#define TEV_LAYER_TYPE3 (1u << 1)
#define TEV_LAYER_ALPHA_BLEND (1u << 13)
#define TEV_LAYER_WORLD_SPECULAR (1u << 15)
#define TEV_LAYER_WORLD_SPECULAR2 (1u << 20)
static float s_ambient[3]={1,1,1}, s_postMult[4]={1,1,1,1}, s_postAdd[4], s_materialAlpha=1;
static float s_infLightColor[3]={1,1,1};
static u32 s_lightMask=1, s_avdisp_flag_320;
static int s_lightAttnFn=1, s_multi_tc, s_ptTexMtx0Loaded, s_ptTexMtx12Loaded, s_rampInit;
static int s_post_in_tev, s_material_first;
static void *s_custom_material_cb;
static GXTexObj s_rampTex;
static u8 s_rampImg[64];
static u8 unit_to_u8(float x) {return x<=0?0:x>=1?255:(u8)(x*255+0.5f);}
static void load_texmtx0(void) {}
static void compute_pttexmtx0(void) {}
static void compute_pttexmtx12(void) {}
static void GXInitTexObj(GXTexObj *t,void *p,int w,int h,int f,int s,int v,int m) {}
static void GXSetTexCoordGen2(int a,int b,int c,int d,int e,int f) {}
typedef struct { unsigned op; uintptr_t arg[19]; } Recorded;
static Recorded recorded[1024]; static unsigned recorded_count;
static void record(unsigned op, const uintptr_t *args, unsigned n) {
    assert(recorded_count<1024);
    Recorded *r=&recorded[recorded_count++]; memset(r,0,sizeof *r);
    r->op=op; memcpy(r->arg,args,n*sizeof *args);
}
'''
    stubs = []
    for op, (name, types) in enumerate(CALLS.items()):
        args = ', '.join(f'{t} a{i}' for i, t in enumerate(types))
        packed = ', '.join(f'smbita_material_color(a{i})' if t == 'GXColor' else
                           f'(uintptr_t)a{i}' for i, t in enumerate(types))
        stubs.append(f'void {name}({args}) {{ uintptr_t a[]={{ {packed} }}; record({op},a,{len(types)}); }}')
    code += selected + '\n' + '\n'.join(stubs)
    if native:
        code+='''
void smbita_gx_tev_stage(int stage,int coord,int map,const int *cin,const int *ain,const int *cop,const int *aop) {
 uintptr_t a[19]={(uintptr_t)stage,(uintptr_t)coord,(uintptr_t)map};
 for(unsigned j=0;j<4;++j){a[3+j]=cin[j];a[7+j]=ain[j];a[11+j]=cop[j];a[15+j]=aop[j];}record(23,a,19);
}
'''
    code += r'''
static unsigned comparisons;
static void compare(struct GMAModel *model, struct GMAShape *shape) {
    Recorded expected[1024];
    s_multi_tc=0; s_post_in_tev=0; s_material_first=1; recorded_count=0;
    build_tev_material(model,shape);
    unsigned count=recorded_count;
    memcpy(expected,recorded,count*sizeof *expected);
    int multi=s_multi_tc;
    for (unsigned repeat=0;repeat<2;++repeat) {
        s_multi_tc=0; s_post_in_tev=0; s_material_first=1; recorded_count=0;
        smbita_build_material_cached(model,shape);
        assert(count==recorded_count);
        assert(!memcmp(expected,recorded,count*sizeof *expected));
        assert(s_multi_tc==multi && s_post_in_tev==1 && s_material_first==0);
        ++comparisons;
    }
}
static unsigned callbacks;
static void callback(struct BallEnvArg *arg) { ++callbacks; arg->tev.tevStage++; }
int main(void) {
    struct { struct GMAModel model; struct GMATevLayer layers[3]; } asset={0};
    assert(sizeof asset.model==0x40);
    struct GMAShape shape={0}; GXTexObj textures[3]={0};
    asset.model.tevLayerCount=3;
    shape.materialColor=(GXColor){43,92,185,255}; shape.ambientColor=(GXColor){20,50,100,255};
    shape.alpha=255;
    for (unsigned i=0;i<3;++i) { shape.tevLayerIdxs[i]=i; asset.layers[i].texObj=textures+i; }
    for (unsigned color=0;color<5;++color) for (unsigned alpha=0;alpha<6;++alpha)
    for (unsigned layers=0;layers<4;++layers) for (unsigned flags=0;flags<8;++flags) {
        shape.tevLayerCount=layers;
        shape.flags=(flags&1) | ((flags&2)?SHAPE_FLAG_VERT_COLORS:0) | ((flags&4)?8:0);
        for (unsigned i=0;i<3;++i) asset.layers[i].blendMode[3]=(alpha<<4)|color;
        compare(&asset.model,&shape);
    }
    shape.flags=SHAPE_FLAG_SIMPLE_MATERIAL; compare(&asset.model,&shape);
    for (unsigned i=0;i<32;++i) {
        s_ambient[i%3]=i/33.0f; s_materialAlpha=i/32.0f;
        s_postMult[i%4]=i/33.0f; s_postAdd[(i+1)%4]=i/34.0f;
        s_lightMask=i; s_lightAttnFn=i%3; shape.alpha=i*7;
        shape.materialColor.r=i*3;
        compare(&asset.model,&shape);
    }
    shape.flags=0; shape.tevLayerCount=2;
    asset.layers[0].flags=TEV_LAYER_ALPHA_BLEND; compare(&asset.model,&shape);
    asset.layers[0].flags=TEV_LAYER_VIEW_SPECULAR; compare(&asset.model,&shape);
    asset.layers[0].flags=0;
    s_custom_material_cb=(void *)1; unsigned hits=smbita_material_cache_hits;
    compare(&asset.model,&shape); assert(hits==smbita_material_cache_hits);
    s_custom_material_cb=0; s_avdisp_flag_320=(u32)(uintptr_t)callback;
    compare(&asset.model,&shape); assert(callbacks==3);
    assert(smbita_material_cache_hits>900);
    printf("material replay: %u exact command-stream comparisons, %u hits, callbacks preserved\n",
        comparisons,smbita_material_cache_hits);
}
'''
    compile_run(folder, 'native-materials' if native else 'materials', code)


def check_uniforms(folder):
    code = r'''
#include "gx_uniform_cache.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static SmbitaUniformCache c;
static _Alignas(16) unsigned char gpu[65536], keys[65536];
int main(void) {
    int hit; int program;
    uint32_t a[2]={7,9}, b[2]={8,0};
    uint32_t ha=(2166136261u^a[0])*16777619u;
    uint32_t hb=(2166136261u^b[0])*16777619u;
    b[1]=ha^hb^a[1]; /* Deliberately identical hashes, different contents. */
    smbita_uniform_cache_reset(&c,gpu,sizeof gpu,keys,sizeof keys);
    void *first=smbita_uniform_cache_get(&c,&program,a,sizeof a,32,&hit);
    assert(first && !hit && (uintptr_t)first%16==0); memset(first,0x53,32);
    void *other=smbita_uniform_cache_get(&c,&program,b,sizeof b,32,&hit);
    assert(other && !hit && other!=first);
    assert(smbita_uniform_cache_get(&c,&program,a,sizeof a,32,&hit)==first && hit);
    for (unsigned i=0;i<32;++i) assert(((unsigned char *)first)[i]==0x53);
    int program2;
    assert(smbita_uniform_cache_get(&c,&program2,a,sizeof a,32,&hit)!=first && !hit);
    a[0]++; assert(smbita_uniform_cache_get(&c,&program,a,sizeof a,32,&hit)!=first && !hit);
    smbita_uniform_cache_reset(&c,gpu,16,keys,4);
    assert(!smbita_uniform_cache_get(&c,&program,a,sizeof a,32,&hit) && !hit);
    assert(c.fallbacks==1 && c.data_used==0 && c.key_used==0);
    smbita_uniform_cache_reset(&c,gpu,sizeof gpu,keys,sizeof keys);
    for (unsigned i=0;i<10000;++i) {
        uint32_t key=i;
        void *p=smbita_uniform_cache_get(&c,&program,&key,sizeof key,32,&hit);
        if (p) { assert(!hit); memcpy(p,&key,sizeof key); }
    }
    assert(c.data_used<=sizeof gpu && c.key_used<=sizeof keys && c.fallbacks>0);
    printf("uniform cache: collisions, source mutation, program separation, exhaustion and reset passed\n");
}
'''
    compile_run(folder, 'uniforms', code, [ROOT / 'src/gx_uniform_cache.c'])


def check_batches(folder, upstream):
    header = (upstream / 'src/render/gx_gpu.h').read_text()
    definitions = header[header.index('enum { GXD_TRIANGLES'):header.index('struct GxDisplayTiming;')]
    source = (ROOT / 'src/gx_gxm.c').read_text()
    from check_draw_reuse import function
    batch='\n'.join(function(source,n) for n in ('flush_batch','can_batch','queue_draw'))
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
''' + definitions + r'''
typedef struct {struct {unsigned depth_clamp;}key;} VertEntry;
typedef int FragEntry; typedef int SceGxmFragmentProgram; typedef int GxmTexture;
#define SMBITA_VERTEX_PARTICLE 8
static unsigned particle_saved;
typedef struct {unsigned projection,lighting,fog;} UniformTags;
#define DYN_VERTS_PER_SLOT 98304u
#define DIAG_HALF_3D 4
static struct { int trace_current,mode; } diagnostic;
static struct {
    int pend_active, pend_prim, pend_no_cull, pend_has_rects;
    unsigned pend_start,pend_nverts,pend_tc_serial,prof_batch_saved,ring_slot;
    VertEntry *pend_ve; FragEntry *pend_fe; SceGxmFragmentProgram *pend_fp;
    GxDrawConsts pend_dc; GxTevConsts pend_tc;
    UniformTags pend_tags;
    GxmTexture *pend_tex[8], *bound[8];
    struct { void *ptr; } dyn_vbo,dyn_rect;
} gxm;
static unsigned submissions, emitted;
static unsigned expected_first;
static void submit_draw(VertEntry *ve,FragEntry *fe,SceGxmFragmentProgram *fp,
    const GxDrawConsts *c,const GxTevConsts *t,GxmTexture *const tex[8],int prim,int no_cull,
    const void *verts,const void *rects,unsigned n,UniformTags tags) {
    const float *v=verts;
    for (unsigned i=0;i<n;++i) assert(v[i*16]==(float)(expected_first++));
    emitted+=n; ++submissions;
}
''' + batch + r'''
static float vertices[98304*16], rects[98304*4];
int main(void) {
    gxm.dyn_vbo.ptr=vertices; gxm.dyn_rect.ptr=rects;
    for (unsigned i=0;i<98304;++i) vertices[i*16]=i;
    VertEntry ve={0}; FragEntry fe=0; SceGxmFragmentProgram fp=0;
    GxDrawConsts c={0}; GxTevConsts t={0};
    GxDrawCall d={.prim=GXD_QUADS,.nverts=4,.dc=&c,.tc=&t,.tc_serial=1};
    for (unsigned i=0;i<100;++i) queue_draw(&ve,&fe,&fp,&d,i*4);
    assert(submissions==0); flush_batch();
    assert(submissions==1 && emitted==400 && gxm.prof_batch_saved==99);
    queue_draw(&ve,&fe,&fp,&d,400); c.acmp[3]=37;
    queue_draw(&ve,&fe,&fp,&d,404); assert(submissions==2); flush_batch();
    queue_draw(&ve,&fe,&fp,&d,408); t.mat[3]=0.25f; d.tc_serial++;
    queue_draw(&ve,&fe,&fp,&d,412); flush_batch(); assert(submissions==5);
    d.prim=GXD_TRISTRIP; d.nverts=6;
    queue_draw(&ve,&fe,&fp,&d,416); queue_draw(&ve,&fe,&fp,&d,422);
    assert(submissions==7 && emitted==428);
    d.prim=GXD_QUADS; d.nverts=4;
    queue_draw(&ve,&fe,&fp,&d,428); d.rects=rects;
    queue_draw(&ve,&fe,&fp,&d,432); flush_batch(); assert(submissions==9);
    diagnostic.trace_current=1;
    queue_draw(&ve,&fe,&fp,&d,436); queue_draw(&ve,&fe,&fp,&d,440);
    assert(submissions==11);
    diagnostic.trace_current=0; d.rects=0; d.nverts=65536;
    queue_draw(&ve,&fe,&fp,&d,444); d.nverts=4;
    queue_draw(&ve,&fe,&fp,&d,65980); assert(submissions==12); flush_batch();
    assert(emitted==65984 && expected_first==emitted);
    puts("batching: order, alpha/material changes, rect streams, strips, trace mode and 16-bit limit passed");
}
'''
    import re
    code=re.sub(r'queue_draw\(&ve,&fe,&fp,&d,([^;)]+)\)',r'queue_draw(&ve,&fe,&fp,&d,\1,(UniformTags){0})',code)
    compile_run(folder, 'batches', code)


def check_packets(folder, upstream):
    source = (ROOT / 'src/gx_gxm.c').read_text()
    header = (upstream / 'src/render/gx_gpu.h').read_text()
    definitions = header[header.index('enum { GXD_TRIANGLES'):header.index('struct GxDisplayTiming;')]
    entries = source[source.index('typedef struct {\n    int used;'):source.index('typedef struct {\n    void *fb_addr;')]
    helpers = source[source.index('typedef struct {\n    const SceGxmProgramParameter *parameter;'):
                     source.index('static void submit_draw(')]
    packing_start = source.index('    UniformPacket packet;', source.index('static void submit_draw('))
    packing_end = source.index('    for (uint8_t tm = fe->tex_mask;', packing_start)
    packing = source[packing_start:packing_end]
    code = r'''
#include "gx_uniform_cache.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int GxVertKey; typedef int GxFragKey;
typedef int SceGxmProgram; typedef int SceGxmShaderPatcherId;
typedef int SceGxmVertexProgram; typedef int SceGxmFragmentProgram;
typedef struct { unsigned offset; } SceGxmProgramParameter;
#define BLEND_VARIANTS_CAP 64
''' + definitions + entries + r'''
typedef struct { int w,h; } GxmTexture;
static struct { void *ctx; SmbitaUniformCache uniforms; } gxm;
static unsigned writes,reserves,binds;
static void *vertex_buffer,*fragment_buffer;
static float fallback[1024];
static void sceGxmSetUniformDataF(void *p,const SceGxmProgramParameter *param,unsigned start,unsigned n,const float *v) {
    memcpy((float *)p+param->offset+start,v,n*sizeof *v); ++writes;
}
static void sceGxmReserveVertexDefaultUniformBuffer(void *ctx,void **p) { *p=fallback; ++reserves; }
static void sceGxmReserveFragmentDefaultUniformBuffer(void *ctx,void **p) { *p=fallback; ++reserves; }
static void sceGxmSetVertexDefaultUniformBuffer(void *ctx,void *p) { vertex_buffer=p; ++binds; }
static void sceGxmSetFragmentDefaultUniformBuffer(void *ctx,void *p) { fragment_buffer=p; ++binds; }
''' + helpers + '''
static void pack(VertEntry *ve,FragEntry *fe,const GxDrawConsts *c,const GxTevConsts *t,GxmTexture *const tex[8]) {
''' + packing + r'''
}
static _Alignas(16) unsigned char gpu[65536], keys[65536];
int main(void) {
    SceGxmProgram vp=1,fp=2;
    SceGxmProgramParameter mv={0},proj={16},alpha={0},fog={2},sz={6},mat={32};
    VertEntry ve={.prog=&vp,.uniform_bytes=256,.u_mv=&mv,.u_proj=&proj,.u_mat=&mat};
    FragEntry fe={.prog=&fp,.uniform_bytes=128,.has_unifs=1,.u_acmp_ref=&alpha,.u_fog=&fog,
        .texsize_mask=1,.u_texsize={&sz}};
    GxDrawConsts c={0}; GxTevConsts t={0}; GxmTexture texture={64,32};
    GxmTexture *tex[8]={&texture}; c.acmp[3]=0xff00; t.mat[3]=1;
    smbita_uniform_cache_reset(&gxm.uniforms,gpu,sizeof gpu,keys,sizeof keys);
    pack(&ve,&fe,&c,&t,tex);
    assert(writes==6 && gxm.uniforms.misses==2 && reserves==0);
    void *old_vertex=vertex_buffer,*old_fragment=fragment_buffer;
    for (unsigned i=0;i<100;++i) { t.reg[3][2]=i; c.nrm[2]=i; pack(&ve,&fe,&c,&t,tex); }
    assert(writes==6 && gxm.uniforms.hits==200);
    c.mv[0]=5; pack(&ve,&fe,&c,&t,tex);
    assert(writes==9 && vertex_buffer!=old_vertex && fragment_buffer==old_fragment);
    assert(((float *)old_vertex)[0]==0 && ((float *)vertex_buffer)[0]==5);
    c.acmp[3]=0x7f01; pack(&ve,&fe,&c,&t,tex);
    assert(writes==12 && ((float *)fragment_buffer)[0]==1 && ((float *)fragment_buffer)[1]==127);
    assert(((float *)old_fragment)[0]==0 && ((float *)old_fragment)[1]==255);
    texture.w=128; pack(&ve,&fe,&c,&t,tex);
    assert(writes==15 && ((float *)fragment_buffer)[6]==128);
    c.fog[1]=4; pack(&ve,&fe,&c,&t,tex); assert(writes==18);
    t.mat[3]=0.5f; pack(&ve,&fe,&c,&t,tex); assert(writes==21);
    smbita_uniform_cache_reset(&gxm.uniforms,NULL,0,NULL,0);
    pack(&ve,&fe,&c,&t,tex); assert(reserves==2 && writes==27);
    /* Exercise the largest generated shader layouts under ASan. */
    smbita_uniform_cache_reset(&gxm.uniforms,gpu,sizeof gpu,keys,sizeof keys);
    ve.u_nrm=&mv; ve.u_amb=&mat;
    ve.u_lpos=ve.u_ldir=ve.u_lcos=ve.u_ldist=ve.u_lcol=&mat;
    ve.n_lpos=ve.n_ldir=ve.n_lcos=ve.n_ldist=ve.n_lcol=32;
    ve.texmtx_mask=ve.post_mask=255;
    for (unsigned i=0;i<8;++i) { ve.u_texmtx[i]=ve.u_post[i]=&mv; }
    fe.u_tev_c0=fe.u_tev_c1=fe.u_reg=fe.u_konst=fe.u_imtx=fe.u_fog_color=&mat;
    fe.u_efb_scale=&sz; fe.n_reg=16; fe.n_konst=32; fe.n_imtx=24;
    fe.texsize_mask=255;
    for (unsigned i=0;i<8;++i) { fe.u_texsize[i]=&sz; }
    ve.uniform_bytes=fe.uniform_bytes=4096;
    pack(&ve,&fe,&c,&t,tex); unsigned before=writes;
    pack(&ve,&fe,&c,&t,tex); assert(writes==before);
    puts("native uniform packets: 200 repeated blocks reused, live inputs invalidate, unused inputs ignored, old blocks immutable, fallback passed");
}
'''
    compile_run(folder, 'packets', code, [ROOT / 'src/gx_uniform_cache.c'])


def check_lifetime(folder):
    source = (ROOT / 'src/gx_gxm.c').read_text()
    start = source.index('static void ensure_scene(int load_prev) {')
    end = source.index('static void init_builtin_shaders(', start)
    function = source[start:end]
    code = r'''
#include "gx_uniform_cache.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#define DYN_RING_SLOTS 3u
#define UNIFORM_SLOT_BYTES 1024u
#define UNIFORM_KEY_BYTES 1024u
#define SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED 1
#define SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED 0
#define SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED 0
#define LOAD_GXM_BEGIN 1
#define LOAD_VBO_WAIT 2
typedef struct { void *ptr; } GpuMem;
typedef struct OverflowVertices { GpuMem memory; struct OverflowVertices *next; } OverflowVertices;
typedef struct { volatile unsigned *address; unsigned value; } SceGxmNotification;
static struct {
    int in_scene,frame_open,depth_surf; void *ctx,*rt;
    unsigned ring_slot,ring_frame[3],fb_back,shared_cursor[3];
    volatile unsigned *fragment_notify;
    OverflowVertices *overflow[3];
    GpuMem uniform_arena; void *uniform_keys; SmbitaUniformCache uniforms;
    void *fb_sync[3]; int fb_surf[3]; void *bound_vp,*bound_fp,*bound_gxm_tex[8];
} gxm;
static struct { int enabled; } background;
static int background_begin_scene(void) {assert(0);return 0;}
static unsigned waits,finishes;
static unsigned char expected[3][UNIFORM_SLOT_BYTES];
static void gpu_free(GpuMem *p) { free(p->ptr); }
static void sceGxmDepthStencilSurfaceSetForceLoadMode(void *s,int mode) {}
static void sceGxmDepthStencilSurfaceSetForceStoreMode(void *s,int mode) {}
static uint64_t smbita_load_prof_start(void) {return 1;}
static void smbita_load_prof_end(int type,uint64_t t) {}
static int sceGxmBeginScene(void *c,int f,void *r,void *a,void *b,void *s,void *co,void *d) {return 0;}
static void sceGxmFinish(void *ctx) {++finishes;}
static void gxm_fail(const char *s,int error) {assert(0);}
static void apply_viewport_scissor(void) {}
static void apply_depth_cull(void) {}
static int sceGxmNotificationWait(const SceGxmNotification *n) {
    unsigned slot=gxm.ring_slot;
    assert(n->address==gxm.fragment_notify+slot && n->value==gxm.ring_frame[slot]);
    assert(!memcmp(expected[slot],(unsigned char *)gxm.uniform_arena.ptr+slot*UNIFORM_SLOT_BYTES,UNIFORM_SLOT_BYTES));
    *n->address=n->value; ++waits; return 0;
}
''' + function + r'''
int main(void) {
    unsigned notifications[3]={0}; unsigned char arena[3*UNIFORM_SLOT_BYTES]={0},keys[1024];
    gxm.fragment_notify=notifications; gxm.uniform_arena.ptr=arena; gxm.uniform_keys=keys;
    int program,hit;
    for (unsigned frame=1;frame<=12;++frame) {
        unsigned slot=(frame-1)%3; gxm.ring_slot=slot; ensure_scene(0);
        assert(gxm.in_scene);
        smbita_uniform_cache_reset(&gxm.uniforms,arena+slot*UNIFORM_SLOT_BYTES,UNIFORM_SLOT_BYTES,keys,sizeof keys);
        void *p=smbita_uniform_cache_get(&gxm.uniforms,&program,&frame,sizeof frame,128,&hit);
        assert(p && !hit); memset(p,frame,128);
        memcpy(expected[slot],arena+slot*UNIFORM_SLOT_BYTES,UNIFORM_SLOT_BYTES);
        /* Pass changes within one frame must retain overflow vertices and
         * must not recycle/wait on the slot a second time. */
        OverflowVertices *extra=calloc(1,sizeof *extra); extra->memory.ptr=malloc(16);
        gxm.overflow[slot]=extra; unsigned before_waits=waits;
        gxm.in_scene=0; ensure_scene(0);
        assert(waits==before_waits && gxm.overflow[slot]==extra);
        gxm.ring_frame[slot]=frame; gxm.in_scene=0; gxm.frame_open=0;
    }
    assert(waits==9 && finishes==0);
    notifications[0]=gxm.ring_frame[0]; gxm.ring_slot=0; ensure_scene(0);
    assert(waits==9); gxm.in_scene=0; gxm.frame_open=0;
    gxm.fragment_notify=NULL; ensure_scene(0); assert(finishes==1);
    for (unsigned i=0;i<3;++i) while(gxm.overflow[i]) {
        OverflowVertices *old=gxm.overflow[i]; gxm.overflow[i]=old->next;
        gpu_free(&old->memory); free(old);
    }
    puts("GPU lifetime: 12 frames with multiple scenes, live vertices retained across pass changes, slot waits and missing-notification fallback passed");
}
'''
    compile_run(folder, 'lifetime', code, [ROOT / 'src/gx_uniform_cache.c'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('upstream', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    check_material(args.output, args.upstream)
    check_material(args.output, args.upstream,True)
    check_uniforms(args.output)
    check_batches(args.output, args.upstream)
    check_packets(args.output, args.upstream)
    check_lifetime(args.output)
