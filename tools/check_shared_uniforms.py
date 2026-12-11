#!/usr/bin/env python3
"""Exercise real slot-1 reflection, SDK byte probes and immutable snapshots."""
import argparse
from pathlib import Path
from check_cached_draws import ROOT,compile_run
from check_native_packets import uniform_check

def check(upstream,folder):
    # Reuse the real default-plan ABI fixture, replacing only the SDK mocks.
    uniform_check(folder,upstream)
    source=(folder/'native-uniforms.c').read_text()
    source=source[:source.index('static uint32_t random_bits')]
    source=source.replace('SCE_GXM_PARAMETER_TYPE_F32,SCE_GXM_PARAMETER_TYPE_F16','SCE_GXM_PARAMETER_TYPE_F32,SCE_GXM_PARAMETER_TYPE_F16,SCE_GXM_PARAMETER_CATEGORY_UNIFORM=0,SCE_GXM_PARAMETER_CATEGORY_UNIFORM_BUFFER=7')
    source=source.replace('unsigned type,index,stride;', 'unsigned type,index,stride,container,category,count;const char*name;')
    source=source.replace('unsigned words;} SceGxmProgram;', 'unsigned words,n;SceGxmProgramParameter p[8];} SceGxmProgram;')
    source+=r'''
static unsigned sceGxmProgramGetParameterCount(const SceGxmProgram*p){return p->n;}
static const SceGxmProgramParameter*sceGxmProgramGetParameter(const SceGxmProgram*p,unsigned i){assert(i<p->n);return p->p+i;}
static const char*sceGxmProgramParameterGetName(const SceGxmProgramParameter*p){return p->name;}
static unsigned sceGxmProgramParameterGetCategory(const SceGxmProgramParameter*p){return p->category;}
static unsigned sceGxmProgramParameterGetContainerIndex(const SceGxmProgramParameter*p){return p->container;}
static const SceGxmProgramParameter*sceGxmProgramFindParameterByName(const SceGxmProgram*p,const char*n){
 for(unsigned i=0;i<p->n;++i)if(!strcmp(n,p->p[i].name))return p->p+i;return NULL;}
static unsigned param_floats(const SceGxmProgramParameter*p,unsigned limit){return p->count<limit?p->count:limit;}
typedef struct {UniformPlan plan;unsigned words,frame,a,b;void*buffer;}SharedUniforms;
typedef struct {void*ptr;}GpuMem;
typedef struct OverflowVertices{GpuMem memory;struct OverflowVertices*next;}OverflowVertices;
#define DYN_RING_SLOTS 3
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE 0
static struct{unsigned prof_frames,ring_slot,shared_cursor[3];GpuMem shared_pool[3];OverflowVertices*overflow[3];FILE*report;}gxm;
static unsigned errors;
static void gxm_fail(const char*s,int v){++errors;}
static int gpu_alloc(GpuMem*m,int t,size_t bytes,int x){m->ptr=calloc(1,bytes);return m->ptr!=NULL;}
static void gpu_free(GpuMem*m){free(m->ptr);m->ptr=NULL;}
'''+(ROOT/'src/gx_shared_uniforms.inc').read_text()+r'''
static SceGxmProgram vertex(void){
 SceGxmProgram p={.n=7};const char*names[]={"Frame","Frame.u_proj","Frame.u_lpos","Frame.u_ldir","Frame.u_lcos","Frame.u_ldist","Frame.u_lcol"};
 unsigned offsets[]={1,0,16,48,80,112,144};
 for(unsigned i=0;i<7;++i)p.p[i]=(SceGxmProgramParameter){.name=names[i],.index=offsets[i],.type=0,.stride=4,.container=1,.category=i?0:7,.count=i==1?16:32};
 return p;
}
int main(void){
 assert(!shared_init(stdout));assert(!gxm.shared_pool[0].ptr);
 shared_vertex_enabled=1;assert(shared_init(stdout));SceGxmProgram program=vertex();SharedUniforms cache={0};
 assert(shared_plan(&program,&cache,0) && cache.words==176 && cache.plan.count==6);
 GxDrawConsts d={0};GxTevConsts t={0};GxmTexture*textures[8]={0};d.proj[0]=42;t.lcol[7][3]=.75f;
 float*first=shared_buffer(&cache,1,1,&d,&t,textures);assert(first[0]==42 && first[175]==.75f);
 unsigned cursor=gxm.shared_cursor[0];assert(shared_buffer(&cache,1,1,&d,&t,textures)==first && gxm.shared_cursor[0]==cursor);
 d.proj[0]=100;float*second=shared_buffer(&cache,2,1,&d,&t,textures);assert(second!=first && first[0]==42 && second[0]==100);
 t.lcol[7][3]=.25f;float*third=shared_buffer(&cache,2,2,&d,&t,textures);assert(third!=second && second[175]==.75f && third[175]==.25f);
 /* A foreign owner's zero tag cannot reuse an old snapshot, even unchanged bytes. */
 void*foreign=shared_buffer(&cache,0,0,&d,&t,textures);assert(shared_buffer(&cache,0,0,&d,&t,textures)!=foreign);
 ++gxm.prof_frames;gxm.ring_slot=1;float*next=shared_buffer(&cache,2,2,&d,&t,textures);assert(next!=third && third[0]==100);
 /* Exhausting an arena must retain all older snapshots in overflow storage. */
 gxm.shared_cursor[1]=SHARED_POOL_BYTES;assert(shared_buffer(&cache,3,2,&d,&t,textures) && gxm.overflow[1]);
 assert(next[175]==.25f && !errors);
 SharedUniforms bad;program.p[2].container=14;assert(!shared_plan(&program,&bad,0));program=vertex();
 program.p[3].stride=8;assert(!shared_plan(&program,&bad,0));program=vertex();
 program.p[0].category=0;assert(!shared_plan(&program,&bad,0));program=vertex();
 program.p[1].index=4090;assert(!shared_plan(&program,&bad,0));
 program=vertex();program.p[2].name="Frame.unexpected";assert(!shared_plan(&program,&bad,0));
 SceGxmProgram fog={.n=3,.p={{.name="Fog",.index=1,.category=7},
 {.name="Fog.u_fog",.container=1,.count=4,.stride=4},
 {.name="Fog.u_fog_color",.index=4,.container=1,.count=4,.stride=4}}};
 assert(shared_plan(&fog,&bad,1) && bad.words==8 && bad.plan.count==2);
 for(unsigned i=0;i<3;++i){while(gxm.overflow[i]){OverflowVertices*o=gxm.overflow[i];gxm.overflow[i]=o->next;gpu_free(&o->memory);free(o);}gpu_free(gxm.shared_pool+i);}
 puts("slot 1: reflected arrays/fog, SDK byte layout, dirty tags, foreign streams, frame isolation, immutable overflow and unsafe-layout rejection passed");
}
'''
    compile_run(folder,'shared-uniforms',source,('-I',str(upstream/'src/render'),'-I',str(upstream/'include'),ROOT/'src/gx_alpha.c'))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.upstream,a.output)
