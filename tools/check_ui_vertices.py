#!/usr/bin/env python3
"""Compare complete UI quads and draw state against the real scalar GX path."""
import argparse
from pathlib import Path
import check_dynamic_vertices as actors
from check_cached_draws import compile_run
from adapt_ui_vertices import CORE,adapt

def check(pc,decomp,folder):
    saved=actors.compile_run;captured=[]
    actors.compile_run=lambda _,__,code:captured.append(code)
    try:actors.check(pc,folder)
    finally:actors.compile_run=saved
    code=captured[0].split('static void be16(')[0]+'\nstatic unsigned s_smbita_ui_quad_batch;\n'+CORE+r'''
static uint32_t random_state=7;
static float value(void){random_state=random_state*1664525u+1013904223u;return (float)(int32_t)random_state/16384;}
int main(void){
 GxCore expected;float expected_tris[4096*48];unsigned expected_count;int expected_dup,expected_flush;
 for(unsigned run=0;run<4096;++run){
   GxCore original={0};float p[4][2],uv[4][2],z=value();
   for(unsigned i=0;i<4;++i)for(unsigned j=0;j<2;++j){p[i][j]=value();uv[i][j]=value();}
   original.current_prim_type=(run&1)?0x80:0x98;original.current_vtx_fmt=run%8;
   original.vertex_count=run%257;original.batch_has_texcoord=(run>>1)&1;
   for(unsigned i=0;i<MAX_BATCH_VERTS*16;++i)original.vertex_buffer[i]=value();
   unsigned initial_dup=original.current_prim_type==0x98 && (run&4);
   for(unsigned pass=0;pass<2;++pass){
     core=original;g_core=&core;s_dl_batch=(run>>3)&1;s_dl_dup_first=initial_dup;s_dl_flushed=0;ntri=0;
     s_smbita_ui_quad_batch=0;
     if(!pass && core.vertex_count)gx_flush_batch(&core); /* first bulk packet drains a non-UI batch */
     if(!pass){GXBegin(0x80,7,4);for(unsigned i=0;i<4;++i){GXPosition3f32(p[i][0],p[i][1],z);GXTexCoord2f32(uv[i][0],uv[i][1]);}}
     else smbita_gx_ui_quad(p,uv,z);
     if(!pass){expected=core;expected_count=ntri;expected_dup=s_dl_dup_first;expected_flush=s_dl_flushed;memcpy(expected_tris,triangles,ntri*48*sizeof(float));}
     else{assert(!memcmp(&expected,&core,sizeof core));assert(ntri==expected_count && s_dl_dup_first==expected_dup && s_dl_flushed==expected_flush);
       assert(!memcmp(expected_tris,triangles,ntri*48*sizeof(float)));}
   }
 }
 g_core=NULL;float p[4][2]={{0}},uv[4][2]={{0}};smbita_gx_ui_quad(p,uv,0);
 puts("UI bulk: 4096 complete scalar/packet buffer and batching comparisons, quad/strip transitions, capacity flushes and absent core passed");
}
'''
    compile_run(folder,'ui-vertices',code)
    for unit in ('sprite','textdraw','bitmap'):
        source=(decomp/'src/main_loop'/f'{unit}.c').read_text();result=adapt(source,unit)
        assert result.count('smbita_gx_ui_quad(')==(3 if unit=='bitmap' else 2)
        (folder/(unit+'-adapted.c')).write_text(result)
    print('Actual UI adapters preserve four audited quad blocks; bitmap adds the optional final orthographic developer overlay')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('decomp',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.decomp,a.output)
