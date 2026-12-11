#!/usr/bin/env python3
"""Compare the actual failed/successful EFB resamplers byte for byte."""
import argparse,json
from pathlib import Path
from adapt_efb_fallback import adapt,HELPER
from check_draw_reuse import function
from check_cached_draws import compile_run

def check(pc,out):
    original=(pc/'src/render/gx_core.c').read_text();changed=adapt(original)
    old=function(original,'copy_cpu_resample').replace('copy_cpu_resample(', 'reference(',1)
    new=function(changed,'copy_cpu_resample')
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned empty_calls,source_pixels,destination_pixels;
static void smbita_load_prof_efb_fallback(unsigned source,unsigned dest) {
 ++empty_calls;source_pixels+=source;destination_pixels+=dest;
}
#define __vita__ 1
static int success,partial,oom,reads,allocs,frees;
static int read_pixels(int x,int y,int W,int H,int z,void *output) {
 ++reads;
 if(!success) {if(partial)memset(output,0x37,(size_t)W*H*4);return 0;}
 if(z)for(int i=0;i<W*H;++i)((float *)output)[i]=(float)((i+x+y)%4096)/1024.0f-1.5f;
 else for(int i=0;i<W*H*4;++i)((uint8_t *)output)[i]=(uint8_t)(i*17+x-y);
 return 1;
}
static const struct {int (*read_pixels)(int,int,int,int,int,void *);} gpu={read_pixels},*g_gpu=&gpu;
static void *checked_malloc(size_t size){++allocs;return oom?NULL:malloc(size);}
static void checked_free(void *ptr){++frees;free(ptr);}
#define malloc checked_malloc
#define free checked_free
'''+HELPER+old+'\n'+new+r'''
#undef malloc
#undef free
static uint8_t expected[1024*544*4+64],actual[sizeof expected];
static unsigned seed=1,cases;
static unsigned random_value(void){seed=seed*1664525u+1013904223u;return seed;}
static void compare(int W,int H,int dw,int dh) {
 assert((size_t)dw*dh*4+64<=sizeof actual);
 for(int z=0;z<2;++z)for(success=0;success<2;++success)for(partial=0;partial<2;++partial)for(oom=0;oom<2;++oom) {
  memset(expected,0xCD,sizeof expected);memset(actual,0xCD,sizeof actual);
  reads=allocs=frees=0;int a=reference(-13,7,W,H,dw,dh,z,expected+32);
  int ref_reads=reads,ref_allocs=allocs,ref_frees=frees;
  reads=allocs=frees=empty_calls=source_pixels=destination_pixels=0;
  int b=copy_cpu_resample(-13,7,W,H,dw,dh,z,actual+32);
  assert(a==b && !memcmp(expected,actual,sizeof actual));
  assert(reads==ref_reads && allocs==ref_allocs && frees==ref_frees);
  assert(empty_calls==(!oom && !success));
  if(empty_calls)assert(source_pixels==(unsigned)(W*H) && destination_pixels==(unsigned)(dw*dh));
  ++cases;
 }
}
int main(void) {
 const int sizes[][4]={{1,1,1,1},{1,3,9,7},{4,4,2,2},{32,36,16,16},{64,73,32,32},
  {128,145,64,64},{96,109,64,64},{960,544,64,64},{720,408,960,544},{3,2,7,13}};
 for(unsigned i=0;i<sizeof sizes/sizeof sizes[0];++i)compare(sizes[i][0],sizes[i][1],sizes[i][2],sizes[i][3]);
 for(unsigned i=0;i<128;++i) {
  int W=1+random_value()%160,H=1+random_value()%160,dw=1+random_value()%80,dh=1+random_value()%80;
  compare(W,H,dw,dh);
 }
 printf("EFB fallback: %u actual reference/optimized comparisons; failed/partial/successful colour+depth readbacks, OOM, up/downsampling, odd/full-frame sizes, guards and call boundaries passed\n",cases);
}
'''
    compile_run(out,'efb-fallback',code)
    report={'actual_source_comparison_cases':2208,'successful_readback_algorithm':'unchanged',
            'failure_output':'exact reference RGB=0,A=255', 'allocation_and_readback_boundaries':'unchanged',
            'scope':'Offline output equivalence, not physical Vita performance or shadow fidelity'}
    (out/'result.json').write_text(json.dumps(report,indent=2)+'\n')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.output)
