#!/usr/bin/env python3
"""Check render/simulation math isolation using actual adapted mathutil bodies."""
import argparse,json,re,subprocess,tempfile
from pathlib import Path
from check_draw_reuse import function
from adapt_mathutil_render import adapt
from adapt_render_profile import adapt as profile

ROOT=Path(__file__).resolve().parents[1]

def body(source,name):
    return function(source,name)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('pc',type=Path);p.add_argument('decomp',type=Path);p.add_argument('out',type=Path)
    a=p.parse_args()
    original=(a.pc/'src/game/shim/mathutil.c').read_text()
    generated=adapt(original)
    restored=generated.split('\n',1)[1]
    for name in ('sqrtf','sinf','acosf','sin','cos'):
        restored=restored.replace('smbita_context_'+name+'(',name+'(')
    assert restored==original, 'Math adapter changed code beyond libm dispatch'
    polydisp=(a.decomp/'src/main_loop/polydisp.c').read_text()
    timed=profile(polydisp)
    # Recover the original source after the instrumentation prelude, then
    # unwrap each timing expression. Argument lists have no semicolons.
    restored=timed[timed.index(polydisp[:80]):]
    restored=re.sub(r'SMBITA_RENDER_TIME\(LOAD_RENDER_\w+, ([^;]+)\);',r'\1;',restored)
    assert restored==polydisp, 'Profiling changed render control flow'
    code=r'''
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include "vita_math_context.h"
typedef struct {float x,y,z;} Vec;
static unsigned deterministic;
float pc_sqrtf(float x){++deterministic;return sqrtf(x)+100.0f;}
float pc_sinf(float x){++deterministic;return sinf(x)+100.0f;}
float pc_acosf(float x){++deterministic;return acosf(x)+100.0f;}
double pc_sin(double x){++deterministic;return sin(x)+100.0;}
double pc_cos(double x){++deterministic;return cos(x)+100.0;}
'''
    for name in ('vec_sq_len','math_sqrt','math_rsqrt','vec_normalize_len','vec_set_len'):
        code+=body(generated,name)+'\n'
    code+=r'''
int main(void){
  assert(smbita_render_math_depth==0);
  assert(math_sqrt(4)==102 && deterministic==1);
  assert(math_sqrt(-1)==0 && math_sqrt(NAN)==0 && deterministic==1);
  assert(isinf(math_rsqrt(0)) && deterministic==1);
  smbita_render_math_begin();
  for(unsigned i=1;i<=10000;++i){
    float x=(float)i/31.0f;
    assert(math_sqrt(x)==sqrtf(x));
    assert(math_rsqrt(x)==1.0f/sqrtf(x));
    assert(smbita_context_sinf(x)==sinf(x));
    assert(smbita_context_acosf(0.5f)==acosf(0.5f));
    assert(smbita_context_sin(x)==sin(x));
    assert(smbita_context_cos(x)==cos(x));
  }
  assert(deterministic==1);
  Vec v={3,4,0},zero={0,0,0},dst;
  assert(fabsf(vec_normalize_len(&v)-5)<1e-6f);
  assert(fabsf(v.x-0.6f)<1e-6f && fabsf(v.y-0.8f)<1e-6f);
  assert(vec_normalize_len(&zero)==0 && zero.x==0 && zero.y==0 && zero.z==0);
  Vec src={3,4,0};vec_set_len(10,&src,&dst);
  assert(dst.x==6 && dst.y==8 && dst.z==0);
  smbita_render_math_begin();smbita_render_math_end();
  assert(math_sqrt(4)==2 && smbita_render_math_depth==1);
  smbita_render_math_end();
  assert(smbita_render_math_depth==0 && math_sqrt(4)==102);
  assert(smbita_context_sinf(0)==100);
  assert(smbita_context_acosf(1)==100);
  assert(smbita_context_sin(0)==100);
  assert(smbita_context_cos(0)==101);
  unsigned before=deterministic;v=(Vec){3,4,0};
  vec_normalize_len(&v);assert(deterministic==before+1);
  smbita_render_math_end();assert(smbita_render_math_depth==0);
  puts("10000 native cases; nested render scope, physics dispatch, vector guards passed");
}
'''
    with tempfile.TemporaryDirectory(prefix='smbita-render-math-') as d:
        folder=Path(d);test=folder/'test.c';test.write_text(code);exe=folder/'test'
        subprocess.run(['cc','-std=c11','-O2','-g','-ffp-contract=off','-fno-math-errno',
            '-fsanitize=address,undefined','-fno-pie','-no-pie','-I',str(ROOT/'src'),
            str(test),str(ROOT/'src/vita_math_context.c'),'-lm','-o',str(exe)],check=True)
        output=subprocess.check_output([str(exe)],text=True)
    result={'scope':'Host math dispatch and generated source checks; physical Vita timing is separate',
        'sanitizers':'address,undefined','output':output,'only_math_dispatch_changed':True,
        'render_call_order_unchanged':True}
    a.out.parent.mkdir(parents=True,exist_ok=True);a.out.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result))

if __name__=='__main__':main()
