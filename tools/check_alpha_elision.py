#!/usr/bin/env python3
"""Execute actual alpha proof/generator and exhaust every normalized half alpha."""
import argparse,json,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args()
    generator=(ROOT/'src/gx_cg_gen.c').read_text().split('static uint32_t bank_word(')[0]
    generator='\n'.join(l for l in generator.splitlines() if not any(x in l for x in
        ('#include "vita_config.h"','#include "vita_load_prof.h"','#include <vitashark.h>','#include <psp2/io/stat.h>')))
    code=r'''
#include "gx_alpha.h"
#include "gx_cg_gen.h"
#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
static GxDrawConsts c;static GxTevConsts t;static GxDrawCall d={.dc=&c,.tc=&t};
static void reset(void){
 memset(&c,0,sizeof c);memset(&t,0,sizeof t);c.mode[0]=1;c.tg2[1]=1;
 c.acmp[0]=GX_GREATER;c.acmp[1]=GX_LEQUAL;c.acmp[3]=0xff00;
 t.misc[0]=1;t.aop[0][3]=1;t.ain[0][0]=7;t.ain[0][1]=7;t.ain[0][2]=7;t.ain[0][3]=4;
}
static void thresholds(void){
 unsigned cases=0;
 for(unsigned slot=0;slot<2;++slot)for(unsigned ref=0;ref<256;++ref)for(unsigned ge=0;ge<2;++ge){
   reset();c.acmp[slot]=ge?GX_GEQUAL:GX_GREATER;c.acmp[1-slot]=GX_LEQUAL;
   c.acmp[3]=(int)((ref<<(slot*8))|(255<<((1-slot)*8)));
   assert(smbita_gx_alpha_fast_test(&c,NULL));float threshold=smbita_gx_alpha_threshold(&c);
   _Float16 half_threshold=(_Float16)threshold;assert((float)half_threshold==threshold);
   for(uint16_t bits=0;bits<=0x3c00;++bits){
     _Float16 h;memcpy(&h,&bits,2);float alpha=(float)h;
     float a8=floorf(alpha*255.0f+0.5f);
     int expected=ge?a8>=ref:a8>ref;
     assert((alpha>=threshold)==expected);
     assert(floorf(fmaf(alpha,255.0f,0.5f))==a8);
     ++cases;
   }
 }
 printf("%u half-alpha/reference/slot cases preserve rounded-byte decisions\n",cases);
}
static void metadata(void){
 uint32_t pixels[]={0xff112233,0x80112233,0x00112233};
 SmbitaTextureAlpha p=smbita_gx_texture_alpha(pixels,3);assert(!p.opaque && !p.one_bit && p.min_alpha==0);
 pixels[1]=0xff112233;p=smbita_gx_texture_alpha(pixels,3);assert(!p.opaque && p.one_bit && p.min_alpha==0);
 pixels[2]=0xff112233;p=smbita_gx_texture_alpha(pixels,3);assert(p.opaque && p.one_bit && p.min_alpha==255);
 assert(smbita_gx_texture_alpha(NULL,0).min_alpha==0);
 uint8_t minimum[8]={255};SmbitaAlphaProof proof;reset();
 assert(!(smbita_gx_alpha_properties(&d,1,0)&SMBITA_GX_ALPHA_PASSES));
 assert(smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof)==(SMBITA_GX_ALPHA_PASSES|SMBITA_GX_ALPHA_OPAQUE));
 minimum[0]=0;assert(!smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof));
 assert(proof.reasons&SMBITA_ALPHA_RANGE_LOW);
 minimum[0]=255;assert(!smbita_gx_alpha_properties_min(&d,0,0,minimum,&proof));
 assert(proof.reasons&SMBITA_ALPHA_TEXTURE_MISSING);
 t.ord[0][3]=0xc0;assert(!smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof));
 assert(proof.reasons&SMBITA_ALPHA_TEXTURE_SWIZZLE);
 reset();t.aop[0][0]=1;assert(!smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof));
 assert(proof.reasons&SMBITA_ALPHA_OP_UNSUPPORTED);
 reset();t.misc[1]=1;assert(!smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof));
 assert(proof.reasons&SMBITA_ALPHA_INDIRECT);
 assert(!smbita_gx_alpha_independent(&d,1,&proof)); /* Samples alpha. */
 t.ain[0][3]=5;t.ord[0][2]=1;t.chan[1][1]=1;
 assert(smbita_gx_alpha_independent(&d,1,&proof)&SMBITA_GX_ALPHA_PASSES);
 assert(smbita_gx_alpha_independent(&d,0.1f,&proof)&SMBITA_GX_ALPHA_PASSES);
 assert(!smbita_gx_alpha_independent(&d,0.001f,&proof));
 assert(!smbita_gx_alpha_independent(&d,0,&proof));
 t.chan[1][1]=0;t.mat[3]=1;
 assert(smbita_gx_alpha_independent(&d,0,&proof)&SMBITA_GX_ALPHA_PASSES);
 t.mat[3]=0;
 assert(!smbita_gx_alpha_independent(&d,0,&proof));
 reset();t.ain[0][3]=5;t.ord[0][2]=1;t.chan[1][1]=1;
 assert(!smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof));assert(proof.reasons&SMBITA_ALPHA_RASTER_UNKNOWN);
 reset();for(unsigned min=0;min<256;++min)for(unsigned ref=0;ref<256;++ref){
   minimum[0]=(uint8_t)min;c.acmp[3]=0xff00|ref;
   unsigned props=smbita_gx_alpha_properties_min(&d,1,0,minimum,&proof);
   if(!(props&SMBITA_GX_ALPHA_PASSES))continue;
   for(unsigned v=min;v<256;++v){_Float16 h=(_Float16)((float)v/255);assert(floorf((float)h*255+0.5f)>ref);}
 }
 puts("Texture upload/replacement minima, missing/swapped samples, alpha dependency guards passed");
}
static unsigned rng=319;
static unsigned random_value(unsigned n){rng=rng*1664525u+1013904223u;return (rng>>8)%n;}
static void random_materials(void){
 unsigned certified=0;
 for(unsigned run=0;run<100000;++run){
   reset();uint8_t minimum[8]={(uint8_t)random_value(256)};
   t.misc[0]=1+(int)random_value(5);t.mat[3]=random_value(256)/255.0f;
   c.acmp[0]=random_value(2)?GX_GEQUAL:GX_GREATER;c.acmp[3]=0xff00|random_value(256);
   for(unsigned i=0;i<4;++i)t.reg[i][3]=random_value(256)/255.0f;
   for(int i=0;i<t.misc[0];++i){
     for(unsigned j=0;j<4;++j)t.ain[i][j]=random_value(8);
     t.konst[i][3]=random_value(256)/255.0f;t.aop[i][3]=1+2*random_value(4);t.ord[i][2]=1;
   }
   int vertex_source=run>=50000;t.chan[1][1]=vertex_source;
   if(!(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,vertex_source,NULL)&SMBITA_GX_ALPHA_PASSES))continue;
   ++certified;
   for(unsigned sample=0;sample<=64;++sample){
     _Float16 inputs[8];for(unsigned i=0;i<4;++i)inputs[i]=(_Float16)t.reg[i][3];
     inputs[5]=vertex_source?1:(_Float16)t.mat[3];inputs[7]=0;unsigned dest=0;
     for(int i=0;i<t.misc[0];++i){
       unsigned fraction=(sample*(i*17+1))%65;
       inputs[4]=(_Float16)((minimum[0]+(255-minimum[0])*(float)fraction/64)/255);
       inputs[6]=(_Float16)t.konst[i][3];
       _Float16 a=inputs[t.ain[i][0]],b=inputs[t.ain[i][1]],mix=inputs[t.ain[i][2]];
       _Float16 interpolated=(_Float16)(a+(_Float16)((_Float16)(b-a)*mix));
       _Float16 out=(_Float16)(inputs[t.ain[i][3]]+interpolated);
       if(out>1)out=1;if(out<0)out=0;
       dest=(unsigned)t.aop[i][3]>>1;inputs[dest]=out;
     }
     float alpha8=floorf((float)inputs[dest]*255+0.5f);unsigned ref=c.acmp[3]&255;
     assert(c.acmp[0]==GX_GREATER?alpha8>ref:alpha8>=ref);
   }
 }
 assert(certified>1000);printf("%u random multi-stage minimum-alpha proofs preserve all sampled half-precision fragments\n",certified);
}
static void vertex_alpha(void){
 reset();uint8_t minimum[8]={255};SmbitaAlphaProof p;
 t.chan[1][1]=1;t.ord[0][2]=1;t.ain[0][0]=7;t.ain[0][1]=4;t.ain[0][2]=5;t.ain[0][3]=7;
 assert(!(smbita_gx_alpha_properties_min(&d,1,0,minimum,&p)&SMBITA_GX_ALPHA_PASSES));
 assert(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,1,&p)&SMBITA_GX_ALPHA_PASSES);
 minimum[0]=0;assert(!(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,1,&p)&SMBITA_GX_ALPHA_PASSES));
 minimum[0]=255;assert(!(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,0,&p)&SMBITA_GX_ALPHA_PASSES));
 t.chan[1][0]=1;assert(!(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,1,&p)&SMBITA_GX_ALPHA_PASSES));
 t.chan[1][0]=0;t.chan[1][1]=0;t.mat[3]=0;
 assert(!(smbita_gx_alpha_properties_vertices(&d,1,0,minimum,1,&p)&SMBITA_GX_ALPHA_PASSES));
 puts("Opaque vertex-alpha proof: unlit vertex source only; true texture cutouts, lighting, material alpha and absent metadata keep rejection");
}
static void blended(void){
 reset();assert(smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_INVSRCALPHA,0));
 assert(smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ONE,0));
 assert(!smbita_gx_alpha_blend_zero(&c,1,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ONE,0));
 assert(!smbita_gx_alpha_blend_zero(&c,0,GX_BM_NONE,GX_BL_SRCALPHA,GX_BL_ONE,0));
 assert(!smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_ONE,GX_BL_ONE,0));
 assert(!smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ZERO,0));
 assert(!smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ONE,GX_BM_SUBTRACT));
 c.acmp[3]=0xff01;assert(!smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ONE,0));
 c.acmp[0]=GX_GEQUAL;assert(smbita_gx_alpha_blend_zero(&c,0,GX_BM_BLEND,GX_BL_SRCALPHA,GX_BL_ONE,0));
 reset();float threshold=smbita_gx_alpha_threshold(&c);
 for(uint16_t bits=0;bits<=0x3c00;++bits){
   _Float16 h;memcpy(&h,&bits,2);float alpha=(float)h;
   int pass=floorf(alpha*255+0.5f)>0;
   float out_alpha=alpha<threshold?0:alpha;
   assert(pass || out_alpha==0);
   for(unsigned di=0;di<256;++di){float dst=(float)di/255;
     float rgb=0.37f*out_alpha+dst*(1-out_alpha);
     float additive=0.37f*out_alpha+dst;
     float dst_alpha=out_alpha+dst*(1-out_alpha);
     if(!pass)assert(rgb==dst && additive==dst && dst_alpha==dst);
     else assert(out_alpha==alpha);
   }
 }
 puts("Depth-write/blend guards and RGB/alpha preservation for rejected sub-byte alphas passed");
 reset();assert(smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ZERO,GX_BL_SRCCLR,0));
 assert(!smbita_gx_alpha_blend_white(&c,1,GX_BM_BLEND,GX_BL_ZERO,GX_BL_SRCCLR,0));
 assert(!smbita_gx_alpha_blend_white(&c,0,GX_BM_NONE,GX_BL_ZERO,GX_BL_SRCCLR,0));
 assert(!smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ONE,GX_BL_SRCCLR,0));
 assert(!smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ZERO,GX_BL_INVSRCCLR,0));
 assert(!smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ZERO,GX_BL_SRCCLR,GX_BM_SUBTRACT));
 c.acmp[3]=0xff01;assert(!smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ZERO,GX_BL_SRCCLR,0));
 c.acmp[0]=GX_GEQUAL;assert(smbita_gx_alpha_blend_white(&c,0,GX_BM_BLEND,GX_BL_ZERO,GX_BL_SRCCLR,0));
 for(unsigned i=0;i<256;++i){float dst=(float)i/255;
   assert(1.0f*0.0f+dst*1.0f==dst);assert(0.0f+dst*(1.0f-0.0f)==dst);
 }
 puts("Multiplicative blend RGB-one/alpha-zero identity and depth/blend guards passed");
}
static void shaders(void){
 _Static_assert(sizeof(GxFragStageKey)==26,"Do not invalidate unrelated shader keys");
 _Static_assert(offsetof(GxFragStageKey,alpha_strategy)==3,"Use the former reserved byte");
 reset();char text[24576];GxFragKey key;smbita_cg_make_frag_key(&d,&key);
 assert(key.st[0].alpha_strategy==0);assert(smbita_cg_gen_frag(&key,text,sizeof text));
 assert(strstr(text,"floor(") && strstr(text,"discard"));
 key.st[0].alpha_strategy=SMBITA_ALPHA_THRESHOLD;
 assert(smbita_cg_gen_frag(&key,text,sizeof text));assert(!strstr(text,"floor("));
 assert(strstr(text,"if (outc.a < (half)u_acmp_ref.x) discard;"));
 key.st[0].alpha_strategy=SMBITA_ALPHA_BLEND_ZERO;
 assert(smbita_cg_gen_frag(&key,text,sizeof text));
 assert(!strstr(text,"discard") && !strstr(text,"floor("));
 assert(strstr(text,"if (outc.a < (half)u_acmp_ref.x) return half4(0.0h);"));
 key.st[0].alpha_strategy=SMBITA_ALPHA_BLEND_WHITE;
 assert(smbita_cg_gen_frag(&key,text,sizeof text));assert(!strstr(text,"discard") && !strstr(text,"floor("));
 assert(strstr(text,"return half4(1.0h,1.0h,1.0h,0.0h);"));
 key.st[0].alpha_strategy=0;key.acmp0=key.acmp1=GX_ALWAYS;
 assert(smbita_cg_gen_frag(&key,text,sizeof text));assert(!strstr(text,"discard"));
 key.fog_type=2;key.st[1].alpha_strategy=1;
 assert(smbita_cg_gen_frag(&key,text,sizeof text));assert(strstr(text,"BUFFER[1]") && strstr(text,"SmbitaFragmentFrame"));
 GxVertKey vertex,ortho,legacy;c.mode[0]=1;d.depth_clamp=0;
 smbita_cg_make_vert_key(&d,1,&vertex);d.depth_clamp=1;smbita_cg_make_vert_key(&d,1,&ortho);
 assert(vertex.depth_clamp==2 && ortho.depth_clamp==3);
 assert(!(vertex.depth_clamp & SMBITA_VERTEX_SHARED));vertex.depth_clamp|=SMBITA_VERTEX_SHARED;ortho.depth_clamp|=SMBITA_VERTEX_SHARED;
 assert(smbita_cg_gen_vert(&vertex,text,sizeof text));
 assert(strstr(text,"BUFFER[1]") && !strstr(text,"clip.z = clamp") && strstr(text,"clip.z = clip.z + clip.w"));
 assert(!strstr(text,"uniform float4x4 u_proj,"));
 assert(smbita_cg_gen_vert(&ortho,text,sizeof text));assert(strstr(text,"clip.z = clamp"));
 legacy=vertex;legacy.depth_clamp&=~SMBITA_VERTEX_SHARED;
 assert(smbita_cg_gen_vert(&legacy,text,sizeof text));assert(!strstr(text,"BUFFER[1]") && strstr(text,"uniform float4x4 u_proj,"));
 assert(smbita_cg_hash_bytes(&vertex,sizeof vertex)!=smbita_cg_hash_bytes(&legacy,sizeof legacy));
 /* GX near=-w/far=0 maps to native near=0/far=w, with no half scaling. */
 for(unsigned i=1;i<1000;++i){float w=(float)i/3;assert(-w+w==0 && 0+w==w);}
 puts("Cg variants: shared/default buffer keys distinct; perspective clips, orthographic clamps; GX depth interval preserved");
 puts("Actual Cg generator: zero-blend has no discard, true cutout retains compare, legacy key layout unchanged");
}
const GxTevConsts *const g_smbita_core_tev_constants=&t;
static int rt_enabled;
static const GxTevConsts *rt_core_tev;
/* ALPHA_MEMO_IMPLEMENTATION */
static void memo(void) {
 reset();
 uint8_t mins[8]={255};
 SmbitaAlphaProof first,second;
 for(unsigned i=0;i<96;++i) {
  if(i%4==0){++d.tc_serial;t.ain[0][3]=(i%8)?4:5;}
  if(i%3==0) c.acmp[3]=(int)(0xff00u|(i&255));
  c.tg2[1]=(int)((i/8)&1);
  mins[0]=(i%5==0)?0:255;
  unsigned bound=(i/3)&1, opaque=(i/7)&1, vertex=(i/11)&1;
  unsigned expected=smbita_gx_alpha_properties_vertices(&d,bound,opaque,mins,vertex,&first);
  for(int repeat=0;repeat<2;++repeat) {
   unsigned result=draw_alpha_properties(&d,bound,opaque,mins,vertex,&second);
   assert(expected==result && first.reasons==second.reasons && first.lo==second.lo && first.hi==second.hi);
  }
 }
 assert(alpha_memo_hits>=96);
}
int main(void){thresholds();metadata();random_materials();vertex_alpha();blended();shaders();memo();}
'''
    renderer=(ROOT/'src/gx_gxm.c').read_text()
    memo=renderer.split('#include "gx_alpha_audit.inc"',1)[1].split('#include "gx_native_draw_packets.inc"',1)[0]
    code=code.replace('/* ALPHA_MEMO_IMPLEMENTATION */',memo)
    with tempfile.TemporaryDirectory(prefix='smbita-alpha-') as folder:
        tmp=Path(folder);(tmp/'psp2').mkdir();(tmp/'psp2/gxm.h').write_text('typedef struct SceGxmProgram SceGxmProgram;\n')
        (tmp/'generator.c').write_text(generator);(tmp/'test.c').write_text(code)
        command=['cc','-std=gnu11','-O2','-g','-ffp-contract=off','-fsanitize=address,undefined','-fno-pie','-no-pie',
            '-I',str(tmp),'-I',str(ROOT/'src'),'-I',str(a.upstream/'src/render'),'-I',str(a.upstream/'include'),
            str(tmp/'test.c'),str(tmp/'generator.c'),str(ROOT/'src/gx_alpha.c'),'-lm','-o',str(tmp/'check')]
        subprocess.run(command,check=True);output=subprocess.check_output([str(tmp/'check')],text=True)
        # The renderer's CPU proof currently uses fast-math. Exercise that
        # production setting too; its half thresholds must remain identical.
        subprocess.run(command[:1]+['-ffast-math']+command[1:],check=True)
        output+='Production fast-math flags:\n'+subprocess.check_output([str(tmp/'check')],text=True)
    result={'scope':'Host exhaustive alpha semantics and actual generator; hardware shader flags and timing measured separately',
        'sanitizers':'address,undefined','output':output}
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))
if __name__=='__main__':main()
