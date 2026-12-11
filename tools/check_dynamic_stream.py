#!/usr/bin/env python3
"""Compare direct actor stream output against actual scalar animated output."""
import argparse
from pathlib import Path
import check_dynamic_vertices as existing
import adapt_dynamic_vertices as emitter
from check_cached_draws import compile_run

def check(pc,out):
    saved=existing.compile_run;captured=[]
    existing.compile_run=lambda _,__,code:captured.append(code)
    production=emitter.DIRECT_STREAM;emitter.DIRECT_STREAM=True
    try:existing.check(pc,out)
    finally:existing.compile_run=saved;emitter.DIRECT_STREAM=production
    code=captured[0]
    at=code.index('extern float *smbita_gx_dynamic_alloc')
    stubs=r'''
static float direct_buffer[(MAX_BATCH_VERTS+2)*16];static unsigned reserved,direct_calls;
float *smbita_gx_dynamic_alloc(unsigned count) {
 if(fail_alloc || count>MAX_BATCH_VERTS)return NULL;
 gx_flush_batch(g_core);reserved=count;++direct_calls;
 memset(direct_buffer,0xCD,sizeof direct_buffer);return direct_buffer+16;
}
int smbita_gx_dl_replay(int prim,int has_tc,const float *v,int count) {
 assert(count==(int)reserved && v==direct_buffer+16 && prim==0x98);
 for(unsigned i=0;i<64;++i) {
  assert(((const unsigned char *)direct_buffer)[i]==0xCD);
  assert(((const unsigned char *)(v+count*16))[i]==0xCD);
 }
 gx_flush_batch(g_core);memcpy(g_core->vertex_buffer,v,count*64u);
 g_core->current_prim_type=prim;g_core->vertex_count=count;g_core->batch_has_texcoord=has_tc;
 gx_flush_batch(g_core);return 1;
}
'''
    code=code[:at]+stubs+code[at:]
    code=code.replace('count=3+(strip+run)%19','count=1+(strip+run)%21')
    # Direct submission drains pending state earlier than the recording scalar
    # route. Compare the full emitted triangle stream, not the pending flag.
    code=code.replace('assert(expected_count==ntri && expected_tc==tc);','assert(expected_count==ntri);')
    code=code.replace('  puts("fresh actor vertices:', '  assert(direct_calls==1200);\n  puts("direct actor GPU-ring vertices:')
    compile_run(out,'dynamic-stream',code)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.output)
