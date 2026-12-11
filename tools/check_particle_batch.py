#!/usr/bin/env python3
"""Execute the actual confetti preparation and independent lighting/texgen references."""
import argparse,ctypes,json,subprocess
from pathlib import Path
from check_cached_draws import compile_run
from prepare_shader_variants import generator,ROOT

def check(pc,out):
    code=r'''
#include "gx_particle_batch.h"
#include "gx_render_policy.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static uint32_t seed=13;
static unsigned random_value(void){seed=seed*1664525u+1013904223u;return seed;}
static float value(void){return (int)(random_value()%2001-1000)/1000.0f;}
static void matrix(float *m){for(unsigned i=0;i<16;++i)m[i]=value();m[3]=m[7]=m[11]=0;m[15]=1;}
static void multiply(const float *m,const float *v,int w,double *out){
 for(unsigned row=0;row<3;++row){out[row]=m[12+row]*w;for(unsigned col=0;col<3;++col)out[row]+=(double)m[col*4+row]*v[col];}
}
static double clamp(double x){return fmin(1,fmax(0,x));}
static double dot(const double *a,const double *b){double sum=0;for(unsigned i=0;i<3;++i)sum+=a[i]*b[i];return sum;}
static void reference_light(const GxTevConsts *t,unsigned channel,const float *v,const double *p,const double *normal,double *out){
 const float *material=t->chan[channel][1]?v+6:t->mat;
 for(unsigned c=0;c<4;++c){
  double acc=t->chan[channel][2]?v[6+c]:t->amb[c];
  if(!t->chan[channel][0]){out[c]=material[c];continue;}
  for(unsigned light=0;light<8;++light)if(t->chan[channel][3]&(1<<light)){
   double l[3],dir[3];for(unsigned a=0;a<3;++a){l[a]=(double)t->lpos[light][a]-p[a];dir[a]=t->ldir[light][a];}
   double d2=dot(l,l),d=sqrt(d2);for(unsigned a=0;a<3;++a)l[a]/=fmax(d,1e-6);
   double nl=dot(l,normal),diff=t->chanfn[channel][0]==0?1:t->chanfn[channel][0]==1?nl:fmax(nl,0),attenuation=1;
   int fn=t->chanfn[channel][1];
   if(fn==0 || fn==1){
    double cs=fn==1?fmax(0,dot(l,dir)):nl>=0?fmax(0,dot(normal,dir)):0;
    const float *a=t->lcos[light],*k=t->ldist[light];
    double denominator=fn==1?k[0]+k[1]*d+k[2]*d2:k[0]+k[1]*cs+k[2]*cs*cs;
    attenuation=fmax(0,a[0]+a[1]*cs+a[2]*cs*cs)/fmax(denominator,1e-6);
   }
   acc+=diff*attenuation*t->lcol[light][c];
  }
  out[c]=material[c]*clamp(acc);
 }
}
int main(void){
 unsigned checked=0;double worst=0;static GxDrawConsts c,copy;static GxTevConsts t,tc;
 float vertices[12*16],prepared_vertices[36*16];GxDrawCall d={.dc=&c,.tc=&t,.verts=vertices},prepared;int alpha;
 for(unsigned run=0;run<5000;++run){
  memset(&c,0,sizeof c);memset(&t,0,sizeof t);c.mode[0]=1;
  matrix(c.mv);matrix(c.nrm);
  for(unsigned coord=0;coord<3;++coord){matrix(c.texmtx[coord]);matrix(t.tg_post[coord]);}
  for(unsigned a=0;a<4;++a){t.mat[a]=fabsf(value());t.amb[a]=fabsf(value());}
  for(unsigned ch=0;ch<2;++ch){t.chan[ch][0]=(run>>ch)&1;t.chan[ch][1]=(run>>(ch+2))&1;t.chan[ch][2]=(run>>(ch+4))&1;t.chan[ch][3]=(run%4)?3:0;t.chanfn[ch][0]=run%3;t.chanfn[ch][1]=(run/3)%3;}
  for(unsigned light=0;light<2;++light)for(unsigned a=0;a<4;++a){
   t.lpos[light][a]=value()+5;t.ldir[light][a]=value();t.lcol[light][a]=fabsf(value());
   t.lcos[light][a]=fabsf(value());t.ldist[light][a]=fabsf(value())+0.3f;
  }
  unsigned mask=run%8;
  for(unsigned coord=0;coord<3;++coord){unsigned bit=1<<coord,kind=(run>>(coord+1))%3;
   if(kind==1)c.tg[0]|=bit;
   if(kind==2)c.tg[2]|=bit;
   c.tg[1]|=((run+coord)%3)<<(coord*2);
   if(run&1)c.tg[3]|=bit;
   if(run&2)c.tg2[0]|=bit;
   if(run&4)c.tg2[2]|=bit;
  }
  d.prim=run%4;d.nverts=d.prim==GXD_QUADS?4:d.prim==GXD_TRIANGLES?6:3+(run%10);
  for(unsigned i=0;i<(unsigned)d.nverts*16;++i)vertices[i]=value();
  assert(!smbita_particle_prepare(&d,mask,&prepared,&copy,&tc,prepared_vertices,&alpha));
  assert(!memcmp(&c,d.dc,sizeof c) && !memcmp(&t,d.tc,sizeof t));
  unsigned tris=d.prim==GXD_TRIANGLES?d.nverts/3:d.prim==GXD_QUADS?d.nverts/2:d.nverts-2;
  assert(prepared.prim==GXD_TRIANGLES && prepared.nverts==(int)tris*3);
  for(unsigned i=0;i<tris*3;++i){
   unsigned tri=i/3,j=i%3,at=i;
   if(d.prim==GXD_TRISTRIP)at=tri+(j==2?2:((tri&1)?1-j:j));
   if(d.prim==GXD_TRIFAN)at=j?tri+j:0;
   if(d.prim==GXD_QUADS){unsigned q[6]={0,1,2,0,2,3};at=(tri/2)*4+q[i%6];}
   const float *v=vertices+at*16,*actual=prepared_vertices+i*16;
   double p[3],n[3],lit0[4],lit1[4];multiply(c.mv,v,1,p);multiply(c.nrm,v+3,0,n);
   double n2=dot(n,n);if(n2>0)for(unsigned a=0;a<3;++a)n[a]/=sqrt(n2);else{n[0]=n[1]=0;n[2]=1;}
   reference_light(&t,0,v,p,n,lit0);reference_light(&t,1,v,p,n,lit1);
   for(unsigned a=0;a<3;++a){assert(fabs(actual[a]-p[a])<3e-6);double e=fabs(actual[6+a]-lit0[a]);if(e>worst)worst=e;assert(e<2e-4);}
   assert(fabs(actual[9]-lit1[3])<2e-4);
   for(unsigned coord=0;coord<3;++coord)if(mask&(1<<coord)){
    unsigned bit=1<<coord;double uv[3];
    if(c.tg[0]&bit)multiply(c.texmtx[coord],v,1,uv);
    else if(c.tg[2]&bit)multiply(c.texmtx[coord],v+3,1,uv);
    else{unsigned select=(c.tg[1]>>(coord*2))&3;const float *src=v+(select==1?12:select==2?14:10);float xy[3]={src[0],src[1],0};multiply(c.texmtx[coord],xy,1,uv);}
    if((c.tg[0]|c.tg[2])&bit){
     if(c.tg2[2]&bit)uv[2]=1;
     if(!(c.tg[0]&bit) && (c.tg[2]&bit)){
      double l2=dot(uv,uv);if((c.tg[3]&bit) && l2>0)for(unsigned a=0;a<3;++a)uv[a]/=sqrt(l2);
      if(c.tg2[0]&bit){double next[3];for(unsigned a=0;a<3;++a){next[a]=t.tg_post[coord][12+a];for(unsigned b=0;b<3;++b)next[a]+=uv[b]*t.tg_post[coord][b*4+a];}memcpy(uv,next,sizeof next);}
     }
    }
    const float *got=actual+(coord==0?3:coord==1?10:13);for(unsigned a=0;a<3;++a)assert(fabs(uv[a]-got[a])<3e-5);
   }
   ++checked;
  }
  assert(!tc.chan[0][0] && !tc.chan[1][0] && tc.chan[0][1]==1 && tc.chan[1][1]==1);
  assert(!memcmp(tc.cin,t.cin,sizeof t.cin) && !memcmp(tc.ain,t.ain,sizeof t.ain) && !memcmp(tc.reg,t.reg,sizeof t.reg));
 }
 /* The actual five models differ in material/ambient colour and use two
  * normal-generated projected coordinates. Normalized draw constants must
  * match across their different poses/colours so the real queue can merge. */
 GxDrawConsts previous_c;GxTevConsts previous_t;
 memset(&c,0,sizeof c);memset(&t,0,sizeof t);c.mode[0]=1;c.tg[2]=3;c.tg2[0]=3;c.tg2[1]=3;
 t.chan[0][0]=1;t.chan[0][3]=1;t.chanfn[0][0]=2;t.chanfn[0][1]=2;
 t.lpos[0][0]=10;t.lpos[0][1]=5;t.lpos[0][2]=20;
 for(unsigned a=0;a<4;++a)t.lcol[0][a]=1;
 d.prim=GXD_TRISTRIP;d.nverts=4;
 for(unsigned material=0;material<5;++material){
  matrix(c.mv);matrix(c.nrm);for(unsigned coord=0;coord<2;++coord){matrix(c.texmtx[coord]);matrix(t.tg_post[coord]);}
  for(unsigned a=0;a<4;++a){t.mat[a]=material/5.0f;t.amb[a]=(material+1)/6.0f;}t.mat[3]=1;
  assert(!smbita_particle_prepare(&d,3,&prepared,&copy,&tc,prepared_vertices,&alpha) && alpha);
  if(material){assert(!memcmp(&copy,&previous_c,sizeof copy));assert(!memcmp(&tc,&previous_t,sizeof tc));}
  previous_c=copy;previous_t=tc;
 }
 c.mode[1]=1;assert(smbita_particle_prepare(&d,3,&prepared,&copy,&tc,prepared_vertices,&alpha)==PARTICLE_PIPELINE);c.mode[1]=0;
 d.nverts=13;assert(smbita_particle_prepare(&d,3,&prepared,&copy,&tc,prepared_vertices,&alpha)==PARTICLE_GEOMETRY);d.nverts=4;
 assert(smbita_particle_prepare(&d,8,&prepared,&copy,&tc,prepared_vertices,&alpha)==PARTICLE_TEXGEN);
 for(unsigned scene=0;scene<2;++scene)for(unsigned gx=0;gx<2;++gx)for(unsigned pass=0;pass<3;++pass)
 for(unsigned probe=0;probe<2;++probe)for(unsigned render=0;render<4;++render)
 assert(smbita_render_policy(scene,gx,pass,probe,render)==(!gx||pass==2?0:probe?render:scene?3:0));
 printf("Particles: 5000 lighting/texgen/topology cases, %u ordered vertices, max colour error %.9g; guarded fallbacks and policies passed\n",checked,worst);
}
'''
    compile_run(out,'particle-lighting',code,['-ffp-contract=off','-I',str(pc/'src/render'),'-I',str(pc/'include'),'-lm'])
    # Re-run arithmetic under the renderer's actual fast-math compilation mode.
    compile_run(out,'particle-lighting-fast',code,['-ffast-math','-ffp-contract=off','-I',str(pc/'src/render'),'-I',str(pc/'include'),'-lm'])
    generator(pc,out/'generator');lib=ctypes.CDLL(str(out/'generator/generator.so'))
    lib.smbita_cg_gen_vert.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_size_t]
    for fog in (0,1):
        for clamp in (0,1):
            key=bytearray(18);key[0]=1;key[1]=12;key[6]=3;key[14]=fog;key[15]=10|clamp;key[17]=3
            buf=ctypes.create_string_buffer(16384);n=lib.smbita_cg_gen_vert(bytes(key),buf,len(buf));assert n
            cg=buf.value.decode();assert 'float3 a_ptc0' in cg and 'float3 a_ptc1' in cg
            assert 'o_tc0 = a_ptc0.xyz' in cg and 'o_tc1 = a_ptc1.xyz' in cg
            assert 'u_texmtx' not in cg and 'u_nrm' not in cg and 'u_lpos' not in cg and 'BUFFER[1]' not in cg
            assert ('o_eyez = -pos.z' in cg)==bool(fog)
            assert ('clip.z = clamp' in cg)==bool(clamp)
    print('Particle vertex ABI: F32x3 projected coordinates preserved; four default-buffer warm variants; original clip/fog path retained')

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('out',type=Path);a=p.parse_args();a.out.mkdir(parents=True,exist_ok=True);check(a.pc,a.out)
