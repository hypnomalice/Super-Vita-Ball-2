#!/usr/bin/env python3
"""Compare compacted driver-default uniform uploads byte-for-byte."""
import argparse
from pathlib import Path
from check_cached_draws import ROOT,compile_run
from check_native_packets import uniform_check

def check(upstream,folder):
    uniform_check(folder,upstream)
    code=(folder/'native-uniforms.c').read_text().split('static uint32_t random_bits')[0]+r'''
static uint32_t bits=17;
static void random_bytes(void*data,size_t size){unsigned char*p=data;for(size_t i=0;i<size;++i){bits=bits*1664525u+1013904223u;p[i]=bits>>24;}}
int main(void){
 SceGxmProgram program={512};SceGxmProgramParameter params[10];UniformPlan original={0};
 unsigned offsets[]={0,16,32,48,52,56,88,120,152,184};
 unsigned fields[]={offsetof(GxDrawConsts,proj),offsetof(GxDrawConsts,mv),offsetof(GxDrawConsts,nrm),
  offsetof(GxTevConsts,mat),offsetof(GxTevConsts,amb),offsetof(GxTevConsts,lpos),offsetof(GxTevConsts,ldir),
  offsetof(GxTevConsts,lcos),offsetof(GxTevConsts,ldist),offsetof(GxTevConsts,lcol)};
 for(unsigned i=0;i<10;++i){params[i]=(SceGxmProgramParameter){0,offsets[i],4};
  uniform_plan_add(&original,&program,params+i,i<3?UNIFORM_DRAW:UNIFORM_TEV,fields[i],i<3?16:i<5?4:32);assert(original.copy[i].fast);}
 UniformPlan packed=original;uniform_plan_compact(&packed);assert(packed.count==2 && packed.copy[0].count==48 && packed.copy[1].count==168);
 UniformPlan again=packed;uniform_plan_compact(&again);assert(!memcmp(&packed,&again,sizeof packed));
 unsigned char before[2112],after[2112];GxDrawConsts d;GxTevConsts t;GxmTexture*textures[8]={0};
 for(unsigned run=0;run<6000;++run){
  random_bytes(&d,sizeof d);random_bytes(&t,sizeof t);memset(before,0xA5,sizeof before);memset(after,0xA5,sizeof after);
  uniform_plan_upload(&original,before,&d,&t,textures);uniform_plan_upload(&packed,after,&d,&t,textures);
  assert(!memcmp(before,after,sizeof before));
 }
 /* Every barrier must retain its original write sequence/fallback. */
 for(unsigned kind=0;kind<5;++kind){UniformPlan plan={.count=2};plan.copy[0]=original.copy[0];plan.copy[1]=original.copy[1];
  if(kind==0)plan.copy[1].destination_offset+=4;
  if(kind==1)plan.copy[1].source_offset+=4;
  if(kind==2)plan.copy[1].source=UNIFORM_TEV;
  if(kind==3)plan.copy[1].fast=0;
  if(kind==4)plan.copy[1].source=UNIFORM_TEXTURE_SIZE;
  uniform_plan_compact(&plan);assert(plan.count==2);}
 puts("Default uniform compaction: 6000 full buffers/guard bytes identical, dense matrix/light writes 10 -> 2, gaps/owner changes/API/special values retain original operations");
}
'''
    compile_run(folder,'uniform-compaction',code,('-I',str(upstream/'src/render'),'-I',str(upstream/'include'),ROOT/'src/gx_alpha.c'))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.upstream,a.output)
