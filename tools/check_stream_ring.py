#!/usr/bin/env python3
"""Check actual ring reservation/recognition without changing slot lifetimes."""
import argparse
from pathlib import Path
from check_draw_reuse import function
from check_cached_draws import ROOT,compile_run

def check(out):
    source=(ROOT/'src/gx_gxm.c').read_text()
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#define DYN_VERTS_PER_SLOT 256u
enum {SMBITA_DIRECT_STREAM_ENABLED=1}; /* exercise the withdrawn lab route */
static unsigned flushes;
static struct{int ready,in_scene;unsigned ring_slot,dyn_vert_pos;struct{void *ptr;}dyn_vbo;}gxm;
static void flush_batch(void){++flushes;}
'''+function(source,'smbita_gxm_stream_reserve')+'\n'+function(source,'gxm_stream_offset')+r'''
int main(void){
 static float ring[3*DYN_VERTS_PER_SLOT*16];unsigned tests=0;
 gxm.ready=gxm.in_scene=1;gxm.dyn_vbo.ptr=ring;
 for(unsigned slot=0;slot<3;++slot)for(unsigned used=0;used<=256;++used)for(unsigned count=0;count<=257;++count){
  gxm.ring_slot=slot;gxm.dyn_vert_pos=used;unsigned before=flushes;
  float *v=smbita_gxm_stream_reserve(count);int valid=count && count<=256-used;
  assert((v!=NULL)==valid);
  if(valid){assert(v==ring+(slot*256+used)*16 && gxm.dyn_vert_pos==used+count && flushes==before+1);
   unsigned start=999;assert(gxm_stream_offset(v,count,NULL,&start) && start==used);
   assert(!gxm_stream_offset(v,count+1,NULL,&start));
   assert(!gxm_stream_offset((char*)v+4,count,NULL,&start));
   assert(!gxm_stream_offset(v,count,v,&start));
  }else assert(gxm.dyn_vert_pos==used && flushes==before);
  ++tests;
 }
 for(unsigned slot=0;slot<3;++slot){gxm.ring_slot=slot;gxm.dyn_vert_pos=64;
  for(unsigned other=0;other<3;++other){unsigned out=999;
   assert(gxm_stream_offset(ring+other*256*16,32,NULL,&out)==(slot==other));}
 }
 gxm.ready=0;assert(!smbita_gxm_stream_reserve(1));gxm.ready=1;
 gxm.in_scene=0;assert(!smbita_gxm_stream_reserve(1));gxm.in_scene=1;
 gxm.dyn_vbo.ptr=NULL;assert(!smbita_gxm_stream_reserve(1));
 printf("GPU ring: %u actual reserve/bounds/offset combinations, cross-slot rejection, capacity fallback and prior-batch flush passed\n",tests);
}
'''
    compile_run(out,'stream-ring',code)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.output)
