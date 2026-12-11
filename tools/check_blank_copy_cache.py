#!/usr/bin/env python3
"""Exercise actual EFB registry ownership, blank reuse and mutation checks."""
import argparse
from pathlib import Path
from adapt_gx_core import adapt
from check_cached_draws import compile_run

def check(pc,out):
    core=adapt((pc/'src/render/gx_core.c').read_text()).replace('extern unsigned long long platform_get_time_ns(void);','extern uint64_t platform_get_time_ns(void);')
    (out/'core.c').write_text(core)
    code=r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include "core.c"
long g_mtx_trace;int g_perf_on;double g_perf_t[PERF_T_COUNT];long long g_perf_c[PERF_C_COUNT];
uint64_t perf_now(void){return 0;}double perf_ms(uint64_t a,uint64_t b){return 0;}
static int unsupported=1,fail_upload;static unsigned uploads,next_handle;
typedef struct{unsigned revision;int w,h;unsigned pixels[4096];}Texture;
static Texture textures[256];
int smbita_gxm_readback_unavailable(void){return unsupported;}
unsigned smbita_gxm_texture_revision(void *p){return p?((Texture *)p)->revision:0;}
static void image(void **handle,const uint32_t *rgba,int w,int h){
 ++uploads;if(fail_upload)return;
 Texture *t=*handle;
 if(!t){assert(next_handle<256);t=&textures[next_handle++];*handle=t;}
 t->w=w;t->h=h;++t->revision;memcpy(t->pixels,rgba,(size_t)w*h*4);
}
static void wrap(void *p,int s,int t){assert(p);}
static unsigned clears;
static int clear_box[4];
static void clear(const int *box,uint32_t rgba,float z,int force){
 assert(box && force && rgba==s_copy_clear_rgba && z==s_copy_clear_z);
 memcpy(clear_box,box,sizeof clear_box);++clears;
}
static const GxGpu gpu={.tex_image=image,.tex_wrap=wrap,.clear=clear};
int main(void){
 GxCore gl={0};g_core=&gl;g_gpu=&gpu;s_copy_cpu_resample=0;g_perf_on=1;
 unsigned char dest[2112],reference[2048];unsigned rgba[4096];
 for(unsigned i=0;i<4096;++i)rgba[i]=0xFF000000;
 unsigned tested=0;
 for(int w=1;w<=64;w*=2)for(int h=1;h<=64;h*=2){
  memset(dest,0xCD,sizeof dest);memset(reference,0xCD,sizeof reference);
  unsigned bytes=tex_level_bytes(w,h,0x20);tex_encode(reference,(uint8_t *)rgba,w,h,0x20);
  assert(smbita_copy_empty_capture(dest+32,w*2,h*2,w,h,0x20));
  assert(!memcmp(dest+32,reference,bytes));
  int e=tc_slot(dest+32);void *handle=s_tc[e].tex;unsigned before=uploads;
  long long hash_before=g_perf_c[PERF_C_HASHBYTES];
  for(unsigned repeat=0;repeat<50;++repeat){
   memset(dest+32,0x39,bytes);
   assert(smbita_copy_empty_capture(dest+32,w*2,h*2,w,h,0x20));
   assert(s_tc[e].tex==handle && smbita_copy_contents_valid(e,dest+32));
   assert(!memcmp(dest+32,reference,bytes));
  }
  assert(uploads==before && g_perf_c[PERF_C_HASHBYTES]==hash_before);
  for(unsigned i=0;i<32;++i)assert(dest[i]==0xCD && dest[32+bytes+i]==0xCD);
  Texture *t=handle;for(int i=0;i<w*h;++i)assert(t->pixels[i]==0);
  dest[32+bytes/2]=1;assert(!smbita_copy_contents_valid(e,dest+32));
  memset(dest+32,0,bytes);
  tc_upload(e,14,w,h,0,0);assert(!s_tc[e].empty_capture); /* same-size CMPR reinterpretation */
  assert(smbita_copy_contents_valid(e,dest+32)); /* valid FNV after format change */
  assert(smbita_copy_empty_capture(dest+32,w*2,h*2,w,h,0x20));
  assert(s_tc[e].empty_capture && s_tc[e].up_fmt==14);
  ++tested;
 }
 unsigned before=uploads;
 unsupported=0;assert(!smbita_copy_empty_capture(dest+32,128,128,64,64,0x20));unsupported=1;
 assert(!smbita_copy_empty_capture(dest+32,128,128,64,64,0x22));
 assert(!smbita_copy_empty_capture(dest+32,128,128,641,64,0x20));
 s_copy_cpu_resample=2;assert(!smbita_copy_empty_capture(dest+32,128,128,64,64,0x20));s_copy_cpu_resample=0;
 assert(uploads==before);
 static unsigned char other[70][2048];
 for(unsigned i=0;i<70;++i)assert(smbita_copy_empty_capture(other[i],64,64,32,32,0x20));
 int e=tc_slot(other[69]);s_tc[e].empty_capture=0;fail_upload=1;
 assert(smbita_copy_empty_capture(other[69],64,64,32,32,0x20) && !s_tc[e].empty_capture);
 fail_upload=0;assert(smbita_copy_empty_capture(other[69],64,64,32,32,0x20) && s_tc[e].empty_capture);

 GXTexObj obj={0};
 assert(!smbita_repeat_whale_blank(&obj,other[69],32,32,0x20));
 assert(texcopy_init_obj(&obj,other[69],32,32,tex_copy_sample_fmt(0x20),0,0,0));
 before=uploads;
 assert(smbita_repeat_whale_blank(&obj,other[69],32,32,0x20));
 int box[4];pc_efb_rect_to_gl(0,0,32,32,&box[0],&box[1],&box[2],&box[3]);
 assert(clears==1 && !memcmp(clear_box,box,sizeof box) && uploads==before);
 assert(!smbita_repeat_whale_blank(&obj,other[68],32,32,0x20));
 assert(!smbita_repeat_whale_blank(&obj,other[69],32,16,0x20));
 s_tc[e].empty_capture=0;
 assert(!smbita_repeat_whale_blank(&obj,other[69],32,32,0x20) && clears==1);
 printf("Blank I4: %u sizes, 2450 reuse/mutation cycles, zero repeated uploads/hashes, raw/GPU pixel equality, registry eviction, format/capability guards and upload retry passed\n",tested);
}
'''
    compile_run(out,'blank-copy-cache',code,['-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I',str(pc/'src/render'),'-I',str(pc/'include'),'-lm'])

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.output)
