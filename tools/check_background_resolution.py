#!/usr/bin/env python3
"""Check background-pass scheduling and execute the actual resolve expression.

API stubs validate CPU command order only. The build also contains an actual
GPU startup self-check; hardware visuals and timings remain separate evidence.
"""
import argparse
import ast
import re
from pathlib import Path
from check_cached_draws import ROOT, compile_run, check_lifetime


def check_shaders(folder):
    source = (ROOT / 'src/gx_background_gxm.inc').read_text()
    bodies = {}
    for name in ('import', 'resolve', 'world'):
        start = source.index(f'static const char {name}_source[] =')
        end = source.index(';\n', start)
        cg = ''.join(ast.literal_eval(s) for s in re.findall(r'"(?:\\.|[^"\\])*"', source[start:end]))
        body = cg[cg.index('{') + 1:cg.rindex('}')]
        body = re.sub(r'\bhalf4\b', 'V4', body)
        body = body.replace('V4(0.0h)', '(V4){0,0,0,0}')
        body = re.sub(r'(\d+\.\d+)h', r'\1f', body)
        body = body.replace('.r', '[0]').replace('.a', '[3]')
        body = re.sub(r'\bmin\(', 'fminf(', body)
        body = re.sub(r'\bcol\b', '(*output)', body)
        body = re.sub(r'\bdepth\b', '(*output_depth)', body)
        bodies[name] = body
    code = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef float V4 __attribute__((vector_size(16)));
typedef float V2 __attribute__((vector_size(8)));
static V4 textures[4];
static V4 tex2D(int sampler,V2 uv) {return textures[sampler];}
static void resolve(float use_bg,V4 *output,float *output_depth) {
    int base=0,baseZ=1,bg=2,bgZ=3;V2 uv={.25f,.75f};
''' + bodies['resolve'] + r'''
}
static void import_depth(V4 *output,float *output_depth) {
    int z=1;V2 uv={.25f,.75f};
''' + bodies['import'] + r'''
}
static void world_resolve(V4 *output,float *output_depth) {
    int world=0,worldZ=1;V2 uv={.25f,.75f};
''' + bodies['world'] + r'''
}
int main(void) {
    unsigned samples=0;
    for (unsigned v=0;v<256;++v) {
        float x=v/255.0f; textures[0]=(V4){x,x,x,1};textures[1]=(V4){.999f,0,0,0};
        V4 col;float z;resolve(0,&col,&z);
        assert((unsigned)floorf(col[0]*255+.5f)==v && z==textures[1][0]);
        world_resolve(&col,&z);assert(!memcmp(&col,textures,sizeof col) && z==textures[1][0]);
    }
    for (unsigned i=0;i<65536;++i) {
        float za=.5f+i*(.5f/65536),alpha=(i&255)/255.0f;
        textures[0]=(V4){.25f,.5f,.75f,1};textures[1]=(V4){za,0,0,0};
        textures[2]=(V4){.2f*alpha,.4f*alpha,.6f*alpha,alpha};
        V4 col;float z;
        textures[3]=(V4){nextafterf(za,1),0,0,0};resolve(1,&col,&z);
        assert(!memcmp(&col,textures,sizeof col) && z==za); /* native foreground wins */
        textures[3][0]=nextafterf(za,0);resolve(1,&col,&z);
        if (alpha>0) {
            V4 expected=textures[2]+textures[0]*(1-alpha);
            for(unsigned k=0;k<4;++k) assert(fabsf(col[k]-expected[k])<1e-6f);
            assert(z==textures[3][0]);
        } else assert(!memcmp(&col,textures,sizeof col) && z==za);
        import_depth(&col,&z);assert(z==za && col[0]==0 && col[3]==0);
        samples+=3;
    }
    puts("resolve shader: 196608 cases preserve native foreground, premultiplied coverage and single-ULP depth differences; 256 colour round trips passed");
}
'''
    compile_run(folder, 'resolve', code, ['-lm'])


def check_schedule(folder):
    source = (ROOT / 'src/gx_background_gxm.inc').read_text()
    start = source.index('static int background_begin_scene(void) {')
    end = source.index('static int world_selfcheck(FILE *log) {', start)
    functions = source[start:end]
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define FB_W 960u
#define FB_H 544u
#define BG_W 720u
#define BG_H 408u
#define GX_BM_BLEND 1
#define GX_BL_SRCALPHA 4
#define GX_BL_INVSRCALPHA 5
#define GX_LESS 1
#define GX_LEQUAL 3
#define SCE_GXM_SCENE_VERTEX_WAIT_FOR_DEPENDENCY 2
#define SCE_GXM_SCENE_FRAGMENT_SET_DEPENDENCY 1
#define SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED 0
#define SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED 0
#define SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED 1
#define SCE_GXM_REGION_CLIP_NONE 0
#define SCE_GXM_CULL_NONE 0
#define SCE_GXM_DEPTH_FUNC_ALWAYS 7
#define SCE_GXM_DEPTH_WRITE_ENABLED 1
#define SCE_GXM_PRIMITIVE_TRIANGLES 0
#define SCE_GXM_INDEX_FORMAT_U16 0
#define LOAD_GXM_BEGIN 1
enum { BG_PREFIX,BG_LOW,BG_FINAL };
typedef struct {int id;} SceGxmTexture;
typedef struct {int id;} SceGxmColorSurface;
typedef struct {int load,store;} SceGxmDepthStencilSurface;
typedef int SceGxmRenderTarget;
typedef int SceGxmSyncObject;
typedef struct {SceGxmColorSurface prefix_surface,low_surface; SceGxmDepthStencilSurface prefix_ds,low_ds;
    SceGxmTexture prefix_tex,prefix_z,low_tex,low_z;} BackgroundSlot;
static struct {
    void *ctx;unsigned ring_slot,fb_back,draws,prof_draws,prof_dynamic_submits,prof_dynamic_submit_vertices; int in_scene,vp_x,vp_y,vp_w,vp_h;
    SceGxmColorSurface fb_surf[3];SceGxmDepthStencilSurface depth_surf;
    SceGxmRenderTarget *rt;SceGxmSyncObject *fb_sync[3];
    void *blit_vprog,*blit_u_uv,*bound_vp,*bound_fp,*bound_gxm_tex[8];
    struct{void *ptr;}quad_ndc_vbo,idx_quad;
    int blend_type,blend_src,blend_dst,blend_op,depth_cmp,depth_func;
} gxm;
static struct {int enabled,phase,active,used,checking,whole_scene;BackgroundSlot slot[3];SceGxmRenderTarget *target;
    void *import_program,*resolve_program,*resolve_mode;unsigned passes,fallbacks,copies;uint64_t cpu_us;} background;
static unsigned begins,ends,quads,fail_low,errors;static int device_scene;static float last_mode,last_uv[4];
static void sceGxmDepthStencilSurfaceSetForceLoadMode(SceGxmDepthStencilSurface *p,int v){p->load=v;}
static void sceGxmDepthStencilSurfaceSetForceStoreMode(SceGxmDepthStencilSurface *p,int v){p->store=v;}
static uint64_t smbita_load_prof_start(void){return 1;}
static void smbita_load_prof_end(int k,uint64_t t){}
static uint64_t sceKernelGetSystemTimeWide(void){static uint64_t t;return ++t;}
static void gxm_fail(const char *s,int e){++errors;}
static int sceGxmBeginScene(void*c,unsigned flags,SceGxmRenderTarget*rt,void*a,void*b,SceGxmSyncObject*sync,
    SceGxmColorSurface*color,SceGxmDepthStencilSurface*depth){
    assert(!device_scene && depth->load==0);
    if(background.phase==BG_LOW && fail_low){fail_low=0;return -1;}
    if(background.phase==BG_FINAL){assert(flags==2 && depth->store==background.checking);}
    else {assert((flags&1) && depth->store==1 && sync==NULL);}
    ++begins;device_scene=1;return 0;
}
static int sceGxmEndScene(void*c,void*a,void*b){assert(device_scene);device_scene=0;++ends;return 0;}
static void sceGxmFinish(void*c){}
static void apply_viewport_scissor(void){}
static void apply_depth_cull(void){}
static void flush_batch(void){}
static void render_end_frame(void){}
static void sceGxmSetViewport(void*c,float a,float b,float d,float e,float f,float g){}
static void sceGxmSetRegionClip(void*c,int a,unsigned b,unsigned d,unsigned e,unsigned f){}
static void sceGxmSetCullMode(void*c,int v){}
static void sceGxmSetFrontDepthFunc(void*c,int v){}
static void sceGxmSetBackDepthFunc(void*c,int v){}
static void sceGxmSetFrontDepthWriteEnable(void*c,int v){}
static void sceGxmSetBackDepthWriteEnable(void*c,int v){}
static void sceGxmSetVertexProgram(void*c,void*v){}
static void sceGxmSetFragmentProgram(void*c,void*v){}
static float buffer[16];
static void sceGxmReserveVertexDefaultUniformBuffer(void*c,void**p){*p=buffer;}
static void sceGxmReserveFragmentDefaultUniformBuffer(void*c,void**p){*p=buffer;}
static void sceGxmSetUniformDataF(void*b,void*p,int start,int n,const float*v){
    if(n==4)memcpy(last_uv,v,16);else last_mode=*v;
}
static void sceGxmSetFragmentTexture(void*c,int slot,SceGxmTexture*t){}
static void sceGxmSetVertexStream(void*c,int slot,void*p){}
static void sceGxmDraw(void*c,int a,int b,void*p,int n){assert(device_scene && n==6);++quads;}
static int background_begin_scene(void);
static void ensure_scene(int load){if(!gxm.in_scene)background_begin_scene();}
''' + functions + r'''
static void reset(void){
    memset(&gxm,0,sizeof gxm);memset(&background,0,sizeof background);
    background.enabled=1;gxm.vp_w=960;gxm.vp_h=544;
    gxm.blit_u_uv=(void *)1;background.resolve_mode=(void *)2;
    gxm.blend_type=1;gxm.blend_src=4;gxm.blend_dst=5;gxm.depth_cmp=1;gxm.depth_func=3;
    begins=ends=quads=errors=0;device_scene=0;
}
int main(void){
    reset();smbita_gxm_background_begin();assert(background.active && background.phase==BG_LOW);
    assert(begins==2 && ends==1 && quads==1 && background.passes==1);
    smbita_gxm_background_end();assert(!background.active && background.phase==BG_FINAL && background.used);
    assert(begins==3 && ends==2 && quads==2 && last_mode==1);
    assert(last_uv[0]==0 && last_uv[1]==1 && last_uv[2]==1 && last_uv[3]==0);
    smbita_gxm_background_begin();assert(begins==3); /* no second pass this frame */
    reset();gxm.vp_w=240;gxm.vp_h=219;smbita_gxm_background_begin();assert(!begins);
    reset();ensure_scene(0);background_finish(0);assert(last_mode==0 && background.copies==1);
    reset();fail_low=1;smbita_gxm_background_begin();
    assert(errors==1 && background.fallbacks==1 && background.phase==BG_FINAL && last_mode==0);
    reset();assert(background_compatible());gxm.blend_src=1;assert(!background_compatible());
    gxm.blend_src=4;gxm.depth_func=7;assert(!background_compatible());
    reset();background.checking=1;background.phase=BG_FINAL;
    ensure_scene(0);assert(gxm.depth_surf.store==1); /* startup CPU depth readback */
    reset();background.whole_scene=1;background.phase=BG_LOW;
    ensure_scene(0);assert(begins==1 && quads==0 && background.passes==1);
    assert(!smbita_gxm_background_enabled());
    smbita_gxm_background_begin();assert(begins==1 && ends==0); /* no prefix/import */
    smbita_gxm_world_end();assert(begins==2 && ends==1 && quads==1 && background.phase==BG_FINAL);
    smbita_gxm_world_end();assert(begins==2 && ends==1 && quads==1); /* UI/minimap barriers share one resolve */
    puts("background schedule: prefix -> low -> native, no-background copy, small-viewport bypass, one pass per frame and failed-target fallback passed");
}
'''
    compile_run(folder, 'schedule', code)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    check_shaders(args.output)
    check_schedule(args.output)
    check_lifetime(args.output)
