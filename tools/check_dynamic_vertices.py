#!/usr/bin/env python3
"""Compare fresh bulk actor emission with scalar GX output using real helpers."""
import argparse,re
from pathlib import Path
from adapt_gx_core import adapt as adapt_core
from adapt_dynamic_vertices import adapt as adapt_vertices,HELPERS
from check_draw_reuse import function
from check_cached_draws import compile_run

def check(upstream,folder,prepared=False):
    core=adapt_core((upstream/'src/render/gx_core.c').read_text())
    shim=(upstream/'src/game/shim/avdisp_shim.c').read_text()
    edited=adapt_vertices(shim)
    if prepared:
        from adapt_avdisp_shim import adapt as full_adapt
        edited=full_adapt(shim)
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
typedef uint8_t u8;typedef uint16_t u16;typedef uint32_t u32;typedef int16_t s16;
#define MAX_BATCH_VERTS 256
#define POS_S16_SCALE (1.0f/8192.0f)
#define NRM_S16_SCALE (1.0f/16384.0f)
#define TEX_S16_SCALE (1.0f/8192.0f)
typedef struct {int vertex_count,current_prim_type,current_vtx_fmt,batch_has_texcoord;float vertex_buffer[MAX_BATCH_VERTS*16];}GxCore;
static GxCore core,*g_core=&core;
static int s_dl_batch,s_dl_flushed,s_dl_dup_first,fail_alloc;
static float triangles[4096*48];static unsigned ntri;
static void gx_flush_batch(GxCore*g){
  for(int i=2;i<g->vertex_count;++i){
    const float*a=g->vertex_buffer+(i-2)*16,*b=a+16,*c=b+16;
    if(!memcmp(a,b,12)||!memcmp(a,c,12)||!memcmp(b,c,12))continue;
    if(i&1){const float*t=a;a=b;b=t;}
    assert(ntri<4096);memcpy(triangles+ntri*48,a,64);memcpy(triangles+ntri*48+16,b,64);memcpy(triangles+ntri*48+32,c,64);++ntri;
  }g->vertex_count=0;g->batch_has_texcoord=0;
}
'''
    for name in ['core_begin','core_end','core_position3f32','core_normal3f32','core_color4u8','core_texcoord2f32','smbita_gx_dl_alloc']:
        body=function(core,name)
        if name=='smbita_gx_dl_alloc':body=body.replace('if (!gl || count <= 0)','if (fail_alloc || !gl || count <= 0)')
        code+=body+'\n'
    code+=r'''
static void GXBegin(int p,int f,u16 c){core_begin(g_core,p,f,c);}
static void GXEnd(void){core_end(g_core);}
static void GXPosition3f32(float a,float b,float c){core_position3f32(g_core,a,b,c);}
static void GXNormal3f32(float a,float b,float c){core_normal3f32(g_core,a,b,c);}
static void GXColor4u8(u8 a,u8 b,u8 c,u8 d){core_color4u8(g_core,a,b,c,d);}
static void GXTexCoord2f32(float a,float b){core_texcoord2f32(g_core,a,b);}
static void shim_trace(const char*f,...){(void)f;}
struct DrawColor{int useVtxColor;u8 r,g,b,a;};
static int s_post_in_tev;static float s_postMult[4],s_postAdd[4];
'''
    for name in ['rd_u16','rd_s16','post_color_u8','emit_color']:code+=function(shim,name)+'\n'
    if prepared:
        from check_scene_packets import FIXTURE
        from adapt_scene_packets import TOPO_EMIT
        code+=FIXTURE+'\n'+function(shim,'rd_f32')+'\n#include "gx_scene_packets.h"\n'
    code+=HELPERS+'\n'
    if prepared:code+=TOPO_EMIT+'\n'
    for prefix,source in [('ref',shim),('opt',edited)]:
        for name in ['emit_indexed_f32','emit_indexed_s16']:
            code+=function(source,name).replace(name,prefix+'_'+name)+'\n'
    code+=r'''
static void be16(u8*p,unsigned v){p[0]=v>>8;p[1]=v;}
int main(void){
  float f32[32][16];u8 s16v[32][32];u32 stream[256];u8 be_stream[512];
  float expected[4096*48];unsigned cases=0;
  for(unsigned run=0;run<600;++run){
    for(unsigned i=0;i<32;++i){for(unsigned j=0;j<16;++j)f32[i][j]=(float)(run*7+i*31+j)/4096;
      for(unsigned j=0;j<8;++j)be16(s16v[i]+j*2,(run*7+i*31+j)&65535);
      for(unsigned j=0;j<4;++j){((u8*)f32[i])[48+j]=(u8)(i*3+run+j);s16v[i][24+j]=(u8)(i*3+run+j);}}
    unsigned entries=0;for(unsigned strip=0;strip<7;++strip){unsigned count=3+(strip+run)%19;stream[entries++]=count;
      for(unsigned i=0;i<count;++i)stream[entries++]=(i+strip)%32;}
    struct DrawColor col={(int)(run&1),33,128,240,92};s_post_in_tev=(run>>1)&1;
    for(unsigned j=0;j<4;++j){s_postMult[j]=((run+j)%5)*.4f;s_postAdd[j]=((int)((run+j)%7)-3)*.2f;}
    for(unsigned fmt=0;fmt<2;++fmt){
      u32 offsets[256];for(unsigned i=0;i<entries;){unsigned count=stream[i];offsets[i]=count;be16(be_stream+i*2,count);++i;
        for(unsigned v=0;v<count;++v,++i){offsets[i]=stream[i]*64;be16(be_stream+i*2,stream[i]*32);}}
      unsigned expected_count=0;int expected_tc=0;
      for(unsigned pass=0;pass<3;++pass){memset(&core,0,sizeof core);s_dl_dup_first=s_dl_batch=s_dl_flushed=0;ntri=0;fail_alloc=pass==2;
        int tex=(run>>2)&1;u32 attrs=(run&8)?1u<<13:0;
        if(fmt){if(!pass)ref_emit_indexed_s16(be_stream,entries,(u8*)s16v,attrs,&col,tex);else opt_emit_indexed_s16(be_stream,entries,(u8*)s16v,attrs,&col,tex);}
        else {if(!pass)ref_emit_indexed_f32(offsets,entries,(u8*)f32,attrs,&col,tex);else opt_emit_indexed_f32(offsets,entries,(u8*)f32,attrs,&col,tex);}
        int tc=core.batch_has_texcoord;gx_flush_batch(&core);
        if(!pass){expected_count=ntri;expected_tc=tc;memcpy(expected,triangles,ntri*48*sizeof(float));}
        else{assert(expected_count==ntri && expected_tc==tc);assert(!memcmp(expected,triangles,ntri*48*sizeof(float)));}
      }++cases;
    }
  }
  puts("fresh actor vertices: 1200 F32/S16 animated streams, strip parity/joins, vertex/material post-colour, UV/defaults and allocation fallback match scalar triangles");
}
'''
    if prepared:
        code=code.replace('for(unsigned run=0;run<600;++run){','for(unsigned run=0;run<600;++run){\n if(!(run&1)){smbita_scene_cache_invalidate();}\n s_scene_deform_owner=(const struct GMAModel *)1;')
        code=code.replace('(strip+run)%19','(strip+run/2)%19')
        code=code.replace('pass<3','pass<4')
        code=code.replace('fresh actor vertices: 1200','prepared actor topology: 1200')
        code=code.replace('and allocation fallback match scalar triangles','and warm-cache animated vertex freshness/allocation fallback match scalar triangles')
    compile_run(folder,'prepared-actor-vertices' if prepared else 'dynamic-vertices',code)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.upstream,a.output)
