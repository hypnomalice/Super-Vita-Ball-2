#!/usr/bin/env python3
"""Compare actual GX copies with capability bypass/reuse, including clears."""
import argparse
from pathlib import Path
from adapt_gx_core import adapt
from check_cached_draws import compile_run

def check(pc,out):
 out.mkdir(parents=True,exist_ok=True)
 core=adapt((pc/'src/render/gx_core.c').read_text()).replace('extern unsigned long long platform_get_time_ns(void);','extern uint64_t platform_get_time_ns(void);')
 (out/'core.c').write_text(core)
 code=r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include "core.c"
long g_mtx_trace;int g_perf_on=1;double g_perf_t[PERF_T_COUNT];long long g_perf_c[PERF_C_COUNT];
uint64_t perf_now(void){return 0;}double perf_ms(uint64_t a,uint64_t b){return 0;}
void hfr_note_sync_copy(void*p,int x,int y,int w,int h,int dw,int dh,int cf,int ok){}
static int unsupported=1,expanded=1,fail_upload;static unsigned uploads,clears,handles,wraps;
static struct {int box[4];uint32_t rgba;float z;int force;}last_clear;
#define MAX_PIXELS (640*480)
typedef struct{unsigned revision;int w,h,ws,wt;uint32_t pixels[MAX_PIXELS];}Texture;
static Texture textures[32];
int smbita_gxm_readback_unavailable(void){return unsupported;}
int smbita_gxm_expanded_efb_formats(void){return expanded;}
unsigned smbita_gxm_texture_revision(void*p){return p?((Texture*)p)->revision:0;}
static void image(void**p,const uint32_t*rgba,int w,int h){
 ++uploads;if(fail_upload)return;assert(w*h<=MAX_PIXELS);
 if(!*p){assert(handles<sizeof textures/sizeof textures[0]);*p=&textures[handles++];}
 Texture*t=*p;++t->revision;t->w=w;t->h=h;memcpy(t->pixels,rgba,(size_t)w*h*4);
}
static void wrap(void*p,int s,int t){assert(p);++wraps;((Texture*)p)->ws=s;((Texture*)p)->wt=t;}
static int read_pixels(int x,int y,int w,int h,int z,void*out){return 0;}
static int read_box(int x,int y,int w,int h,int dw,int dh,void*out){return 0;}
static void clear(const int*box,uint32_t rgba,float z,int force){
 ++clears;memcpy(last_clear.box,box,sizeof last_clear.box);last_clear.rgba=rgba;last_clear.z=z;last_clear.force=force;
}
static const GxGpu gpu={.tex_image=image,.tex_wrap=wrap,.read_pixels=read_pixels,.read_pixels_box=read_box,.clear=clear};
static unsigned char original[MAX_PIXELS*4+64],dest[3][MAX_PIXELS*4+64];
static uint32_t reference_pixels[MAX_PIXELS];
static void config(int w,int h,int dw,int dh,int cf){s_cp_l=11;s_cp_t=7;s_cp_w=w;s_cp_h=h;s_cp_dw=dw;s_cp_dh=dh;s_cp_fmt=cf;}
static void verify_guards(unsigned char*p,unsigned n){for(unsigned i=0;i<32;++i)assert(p[i]==0xCD&&p[32+n+i]==0xCD);}
int main(void){
 GxCore gl={0};g_core=&gl;g_gpu=&gpu;gl.width=960;gl.height=544;s_out_w=960;s_out_h=544;s_copy_cpu_resample=0;
 s_copy_clear_rgba=0x5274A6FF;s_copy_clear_z=0.375f;
 const int cases[][5]={{640,448,320,224,4},{256,256,128,128,0x28},
   {93,71,37,19,4},{37,29,17,13,0x28},{640,448,320,224,4},
   {512,256,512,256,4},{256,256,256,256,0x2C},{253,255,253,255,0x2C},
   {640,448,640,448,6},{639,447,639,447,6},{63,59,63,59,5},
   {640,448,640,448,5},{33,55,33,55,0},{67,73,67,73,1},
   {37,29,37,29,0x39},{640,480,640,480,6}};
 for(unsigned c=0;c<sizeof cases/sizeof cases[0];++c){
  int dw=cases[c][2],dh=cases[c][3],cf=cases[c][4];config(cases[c][0],cases[c][1],dw,dh,cf);
  unsigned bytes=tex_level_bytes(dw,dh,cf);memset(original,0xCD,sizeof original);
  /* Each reference uses the natural sampler for its new capture. */
  s_tc[tc_slot(original+32)].up_fmt=-1;
  unsupported=0;GXCopyTex_impl(original+32,1);int ref=tc_slot(original+32);
  Texture*rt=s_tc[ref].tex;memcpy(reference_pixels,rt->pixels,(size_t)dw*dh*4);
  int expected_box[4];memcpy(expected_box,last_clear.box,sizeof expected_box);
  verify_guards(original,bytes);
  /* Capability-enabled result must match ordinary failed readback exactly. */
  unsupported=1;unsigned slot=c%3;memset(dest[slot],0xCD,sizeof dest[slot]);
  s_tc[tc_slot(dest[slot]+32)].up_fmt=-1;
  GXCopyTex_impl(dest[slot]+32,1);int e=tc_slot(dest[slot]+32);Texture*t=s_tc[e].tex;
  assert(t!=rt&&!memcmp(dest[slot]+32,original+32,bytes));
  assert(!memcmp(t->pixels,reference_pixels,(size_t)dw*dh*4));verify_guards(dest[slot],bytes);
  unsigned before=uploads,cb=clears;long long hb=g_perf_c[PERF_C_HASHBYTES];
  void*owner=t;
  for(unsigned i=0;i<60;++i){
   wrap(t,1,2); /* per-entry sampler may have changed since previous copy */
   memset(dest[slot]+32,0x39,bytes);GXCopyTex_impl(dest[slot]+32,i&1);
   assert(s_tc[e].tex==owner&&t->ws==0&&t->wt==0&&s_tc[e].empty_capture);
   assert(!memcmp(dest[slot]+32,original+32,bytes));verify_guards(dest[slot],bytes);
   if(i&1){assert(!memcmp(last_clear.box,expected_box,sizeof expected_box));assert(last_clear.rgba==s_copy_clear_rgba&&last_clear.z==s_copy_clear_z&&last_clear.force==1);}
   GXTexObj obj;assert(texcopy_init_obj(&obj,dest[slot]+32,dw,dh,tex_copy_sample_fmt(cf),1,2,0));
   assert(t->ws==1&&t->wt==2&&!memcmp(t->pixels,reference_pixels,(size_t)dw*dh*4));
  }
  assert(uploads==before&&clears==cb+30&&g_perf_c[PERF_C_HASHBYTES]==hb);
  dest[slot][32+bytes/2]=1;assert(!smbita_copy_contents_valid(e,dest[slot]+32));
  GXTexObj changed;assert(!texcopy_init_obj(&changed,dest[slot]+32,dw,dh,tex_copy_sample_fmt(cf),0,0,0));
 }
 /* Equal byte count, different sampling format: GPU pixels must change. */
 unsupported=1;assert(smbita_copy_empty_capture(dest[0],64,64,32,64,4));int e=tc_slot(dest[0]);
 assert(((Texture*)s_tc[e].tex)->pixels[0]==0xFF000000);
 unsigned before=uploads;assert(smbita_copy_empty_capture(dest[0],64,64,64,64,0x28));
 assert(uploads==before+1&&((Texture*)s_tc[e].tex)->pixels[0]==0);
 /* A normal reinterpretation invalidates the proof, then rebuilds correctly. */
 tc_upload(e,4,32,64,0,0);assert(!s_tc[e].empty_capture);
 assert(smbita_copy_empty_capture(dest[0],64,64,64,64,0x28)&&s_tc[e].empty_capture);
 /* Upload failure cannot make a reusable proof; next call must retry. */
 s_tc[e].empty_capture=0;fail_upload=1;before=uploads;
 assert(smbita_copy_empty_capture(dest[0],64,64,64,64,0x28)&&!s_tc[e].empty_capture);
 fail_upload=0;assert(smbita_copy_empty_capture(dest[0],64,64,64,64,0x28)&&s_tc[e].empty_capture&&uploads==before+2);
 /* Unsupported formats, oversize images and verification modes stay native. */
 before=uploads;assert(!smbita_copy_empty_capture(dest[0],640,480,641,224,4));
 assert(!smbita_copy_empty_capture(dest[0],640,480,320,481,4));
 assert(!smbita_copy_empty_capture(dest[0],640,480,32,32,0x22));
 assert(!smbita_copy_empty_capture(dest[0],640,480,32,32,0x30));
 for(int mode=1;mode<=3;++mode){s_copy_cpu_resample=mode;assert(!smbita_copy_empty_capture(dest[0],640,480,320,224,4));}
 s_copy_cpu_resample=0;unsupported=0;assert(!smbita_copy_empty_capture(dest[0],640,480,320,224,4));assert(uploads==before);
 /* A same-sized capture refreshes a pre-existing compatible sampler format,
  * even if that format is different from its natural copy format. */
 unsupported=1;config(32,32,32,32,0x2C);
 s_tc[tc_slot(original+32)].up_fmt=-1;
 s_tc[tc_slot(dest[2]+32)].up_fmt=-1;
 const unsigned char *captures[]={original+32,dest[2]+32};
 for(unsigned i=0;i<2;++i){
  unsupported=(int)i;
  GXCopyTex_impl((void *)captures[i],0);
  GXTexObj obj;assert(texcopy_init_obj(&obj,(void *)captures[i],32,32,4,0,0,0));
  GXCopyTex_impl((void *)captures[i],0);
  int slot=tc_slot((void *)captures[i]);
  assert(s_tc[slot].up_fmt==4&&((Texture *)s_tc[slot].tex)->pixels[0]==0xFF000000);
 }
 /* Bonus glass uses a camera-dependent crop. Reuse its solid black backing
  * while publishing each logical extent and rewriting the exact CPU bytes. */
 int crop=tc_slot(dest[0]+32);
 s_tc[crop].up_fmt=-1;
 config(80,50,40,25,4);GXCopyTex_impl(dest[0]+32,0);
 void *black=s_tc[crop].tex;
 before=uploads;long long hash_before=g_perf_c[PERF_C_HASHBYTES];
 for(int w=41;w<80;++w){
  int h=w-12;
  config(w*2,h*2,w,h,4);
  memset(dest[0],0xCD,sizeof dest[0]);GXCopyTex_impl(dest[0]+32,0);
  int bytes=tex_level_bytes(w,h,4);
  GXTexObj obj;assert(texcopy_init_obj(&obj,dest[0]+32,w,h,4,0,0,0));
  assert(obj.width==w&&obj.height==h&&s_tc[crop].tex==black);
  assert(smbita_copy_contents_valid(crop,dest[0]+32));verify_guards(dest[0],bytes);
 }
 assert(uploads==before&&g_perf_c[PERF_C_HASHBYTES]==hash_before);
 assert(s_tc[crop].hash==tex_hash(dest[0]+32,s_tc[crop].bytes));
 expanded=0;
 assert(!smbita_copy_empty_capture(dest[0]+32,256,256,256,256,0x2C));
 assert(!smbita_copy_empty_capture(dest[0]+32,512,256,512,256,4));
 assert(smbita_copy_empty_capture(dest[0]+32,640,448,320,224,4));
 assert(smbita_copy_empty_capture(dest[0]+32,256,256,128,128,0x28));
 puts("Main Game captures: 16 cases and 960 repeated copies match raw/GPU bytes, with zero repeat uploads or hashes; clears, alias-safe sampler ownership, mutation, format guards and upload retry passed");
}
'''
 compile_run(out,'large-copy-cache',code,['-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I',str(pc/'src/render'),'-I',str(pc/'include'),'-lm'])

if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('output',type=Path);a=p.parse_args();check(a.pc,a.output)
