#!/usr/bin/env python3
"""Check minimap clear scope and unchanged surrounding draw source offline."""
import argparse,re
from pathlib import Path
from adapt_minimap_depth import PRELUDE,CORE,adapt_core,adapt_depth_scopes
from adapt_gx_core import adapt
from check_cached_draws import compile_run

def check(pc,decomp,out):
    original=(decomp/'src/main_loop/minimap.c').read_text()
    result=adapt_depth_scopes(original)
    restored=result
    restored=re.sub(r'smbita_gx_minimap_depth_mask\([12]\);\n        ', '', restored)
    restored=restored.replace('\n        smbita_gx_minimap_depth_mask(0);','')
    assert restored==original
    native=adapt((pc/'src/render/gx_core.c').read_text())
    predicate='gl->projection_type != 0 || s_smbita_minimap_depth_mask == 1'
    assert native.count('d.depth_clamp = '+predicate+';')==1
    assert native.count(CORE)==1
    (out/'minimap-adapted.c').write_text(result)
    (out/'gx-core-adapted.c').write_text(native)
    code=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {
 int current_alpha_compare,current_alpha_comp0,current_alpha_ref0,current_alpha_op;
 int current_alpha_comp1,current_alpha_ref1,projection_type,vertex_count;
} GxCore;
static GxCore *g_core;
static int draws,clamps[8],states[8][6];
'''+PRELUDE+r'''
static void gx_flush_pending(GxCore *gl) {
 if(!gl->vertex_count)return;
 assert(draws<8);
 int state[6]={gl->current_alpha_compare,gl->current_alpha_comp0,gl->current_alpha_ref0,
              gl->current_alpha_op,gl->current_alpha_comp1,gl->current_alpha_ref1};
 memcpy(states[draws],state,sizeof state);
 clamps[draws]=('''+predicate+r''');
 ++draws;gl->vertex_count=0;
}
'''+CORE+r'''
int main(void) {
 for(int enabled=0;enabled<2;++enabled)
 for(int a=0;a<8;++a)for(int b=0;b<8;++b)for(int op=0;op<4;++op)
 for(int projection=0;projection<2;++projection) {
   GxCore gl={enabled,a,255,op,b,128,projection,4};g_core=&gl;
   GxCore saved=gl;draws=0;
   smbita_gx_minimap_depth_mask(1); /* flush original incoming geometry */
   assert(draws==1 && clamps[0]==projection);
   int incoming[6]={enabled,a,255,op,b,128},always[6]={1,7,0,0,7,0};
   assert(!memcmp(states[0],incoming,sizeof incoming));
   gl.vertex_count=4;smbita_gx_minimap_depth_mask(0);
   assert(draws==2 && clamps[1]==1 && !memcmp(states[1],always,sizeof always));
   saved.vertex_count=0;assert(!memcmp(&gl,&saved,sizeof gl));
   gl.vertex_count=4;smbita_gx_minimap_depth_mask(2);
   assert(draws==3 && clamps[2]==projection && !memcmp(states[2],incoming,sizeof incoming));
   gl.vertex_count=4;smbita_gx_minimap_depth_mask(0);
   assert(draws==4 && clamps[3]==projection && !memcmp(states[3],always,sizeof always));
   assert(!memcmp(&gl,&saved,sizeof gl));
   gl.vertex_count=4;gx_flush_pending(&gl);
   assert(clamps[4]==projection && !memcmp(states[4],incoming,sizeof incoming));
   smbita_gx_minimap_depth_mask(0);assert(draws==5);
 }
 g_core=NULL;smbita_gx_minimap_depth_mask(1);smbita_gx_minimap_depth_mask(0);
 puts("Minimap: 1024 incoming alpha/projection states, pending-draw boundaries, near-only clamp, far restore and full alpha-state restoration passed");
}
'''
    compile_run(out,'minimap-depth',code)
    print('Actual minimap source unchanged after removing the two clear scopes; actual native clamp predicate verified')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('pc',type=Path);p.add_argument('decomp',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.decomp,a.output)
