#!/usr/bin/env python3
"""Check actual coarse profiler nesting, attribution and window-counter reset."""
import argparse,json,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('output',type=Path);a=p.parse_args()
    source=(ROOT/'src/vita_load_prof.c').read_text()
    source=source[source.index('typedef struct { uint64_t wall_us;'):source.index('/* End coarse region attribution. */')]
    test=r'''
#include "vita_load_prof.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
int smbita_load_prof_enabled=1;
static struct {uint64_t us[LOAD_PHASE_COUNT];} current;
static SmbitaRegionSnapshot backend;
static uint64_t clock_us;
static unsigned samples,rows;
static char output[32][768];
uint64_t sceKernelGetSystemTimeWide(void){return clock_us;}
void smbita_gxm_prof_snapshot(SmbitaRegionSnapshot *p){*p=backend;++samples;}
void smbita_frame_log_submit(const char *s,size_t n){assert(rows<32 && n<768);memcpy(output[rows],s,n);output[rows++][n]=0;}
'''+source+r'''
static const char *row(const char *name){
 char key[80];snprintf(key,sizeof key,"name=%s ",name);
 for(unsigned i=0;i<rows;++i)if(strstr(output[i],key))return output[i];
 assert(0);return NULL;
}
static uint64_t field(const char *text,const char *name){
 char key[80];snprintf(key,sizeof key," %s=",name);const char *p=strstr(text,key);assert(p);
 return strtoull(p+strlen(key),NULL,10);
}
int main(void){
 clock_us=100;SmbitaRenderScope world=smbita_render_prof_begin(LOAD_RENDER);
 backend.counts[REGION_INPUT_STATIC]=2;backend.counts[REGION_VERT_STATIC]=60;backend.timers[REGION_GXC]=10;
 clock_us=120;SmbitaRenderScope actors=smbita_render_prof_begin(LOAD_RENDER_ACTORS);
 backend.counts[REGION_INPUT_DYNAMIC]=3;backend.counts[REGION_VERT_DYNAMIC]=900;
 backend.timers[REGION_DR]=35;
 clock_us=200;smbita_render_prof_end(LOAD_RENDER_ACTORS,actors);
 backend.timers[REGION_TV]=5;
 clock_us=230;smbita_render_prof_end(LOAD_RENDER,world);
 clock_us=250;SmbitaRenderScope ui=smbita_render_prof_begin(LOAD_RENDER_UI);
 backend.counts[REGION_INPUT_DYNAMIC]+=4;backend.counts[REGION_VERT_DYNAMIC]+=24;
 backend.counts[REGION_SUBMIT_DYNAMIC]=2;backend.counts[REGION_UNIFORM_FAST]=18;
 backend.timers[REGION_FL]=20;
 clock_us=270;smbita_render_prof_end(LOAD_RENDER_UI,ui);
 /* A queued UI batch flushes outside its producer's scope. Attribute the
  * driver execution there without forcing any new batching boundaries. */
 backend.counts[REGION_SUBMIT_DYNAMIC]+=1;backend.timers[REGION_FL]+=4;
 clock_us=300;smbita_render_prof_flush(30);
 assert(current.us[LOAD_RENDER]==130 && current.us[LOAD_RENDER_ACTORS]==80 && current.us[LOAD_RENDER_UI]==20);
 assert(field(row("world_other"),"wall_us")==50);
 assert(field(row("actors"),"wall_us")==80 && field(row("actors"),"in_d")==3);
 assert(field(row("actors"),"v_d")==900 && field(row("actors"),"dr_us")==35);
 assert(field(row("ui"),"wall_us")==20 && field(row("ui"),"in_d")==4);
 assert(field(row("outside"),"gpu_d")==1 && field(row("outside"),"fl_us")==4);
 for(unsigned i=0;i<REGION_COUNTS;++i)assert(region_previous.counts[i]==0);
 memset(&backend,0,sizeof backend);rows=0;clock_us=400;
 actors=smbita_render_prof_begin(LOAD_RENDER_ACTORS);backend.counts[REGION_INPUT_DYNAMIC]=2;
 clock_us=450;smbita_render_prof_end(LOAD_RENDER_ACTORS,actors);clock_us=480;smbita_render_prof_flush(60);
 assert(rows==1 && field(row("actors"),"in_d")==2 && field(row("actors"),"wall_us")==50);
 unsigned before=samples;smbita_load_prof_enabled=0;clock_us=500;
 ui=smbita_render_prof_begin(LOAD_RENDER_UI);smbita_render_prof_end(LOAD_RENDER_UI,ui);smbita_render_prof_flush(90);
 assert(samples==before && rows==1);
 puts("Nested exclusive region wall time, inclusive phase time, static/dynamic inputs, deferred submit attribution, counter reset and disabled path passed");
}
'''
    with tempfile.TemporaryDirectory(prefix='smbita-regions-') as d:
        tmp=Path(d);(tmp/'psp2/kernel').mkdir(parents=True)
        (tmp/'psp2/kernel/processmgr.h').write_text('#include <stdint.h>\nuint64_t sceKernelGetSystemTimeWide(void);\n')
        (tmp/'test.c').write_text(test)
        subprocess.run(['cc','-std=c11','-O2','-g','-fsanitize=address,undefined','-fno-pie','-no-pie',
            '-I',str(tmp),'-I',str(ROOT/'src'),str(tmp/'test.c'),'-o',str(tmp/'test')],check=True)
        output=subprocess.check_output([str(tmp/'test')],text=True)
    result={'scope':'Host execution of actual attribution code; overhead and real region work require Vita run','sanitizers':'address,undefined','output':output}
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))
if __name__=='__main__':main()
