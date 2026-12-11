#!/usr/bin/env python3
"""Check native stage templates, matrix reuse and uniform upload plans offline."""
import argparse
import re
from pathlib import Path
import check_cached_draws as fixtures
from check_cached_draws import compile_run
from check_gx_state_guards import check_state
from adapt_gx_state_guards import function_span
from adapt_gx_core import adapt as adapt_core
from adapt_material_cache import CALLS

ROOT = Path(__file__).resolve().parents[1]


def material_check(folder, upstream):
    # Reuse the established upstream material ABI fixture and its real helpers.
    captured = []
    old = fixtures.compile_run
    fixtures.compile_run = lambda _, __, code, *args: captured.append(code)
    try:
        fixtures.check_material(folder, upstream)
    finally:
        fixtures.compile_run = old
    code = captured[0].split('extern void GXSetChanCtrl(')[0]
    code = code[:code.index('typedef struct { unsigned op; uintptr_t arg[19]; } Recorded;')]
    code += r'''
#include <stdlib.h>
static uintptr_t image[32][16][8];
static void record(unsigned op,const uintptr_t *a,unsigned n){
    unsigned index=(unsigned)a[0];
    if(op==15)index=(unsigned)a[1];
    if(op>=16)index=0;
    assert(index<16 && n<=7);memcpy(image[op][index],a,n*sizeof *a);
}
static uintptr_t smbita_material_color(GXColor c){u32 v;memcpy(&v,&c,4);return v;}
'''
    for op, (name, types) in enumerate(CALLS.items()):
        args = ','.join(f'{t} a{i}' for i, t in enumerate(types))
        values = ','.join(f'smbita_material_color(a{i})' if t == 'GXColor' else f'(uintptr_t)a{i}'
                          for i, t in enumerate(types))
        code += f'void {name}({args}){{uintptr_t a[]={{{values}}};record({op},a,{len(types)});}}\n'
    code += r'''
void smbita_gx_tev_stage(int s,int coord,int map,const int*c,const int*a,const int*co,const int*ao){
    g_GXSetTevOrder_wrapper(s,coord,map,4);
    GXSetTevColorIn_cached(s,c[0],c[1],c[2],c[3]);
    GXSetTevColorOp_cached(s,co[0],co[1],co[2],co[3]&1,co[3]>>1);
    GXSetTevAlphaIn_cached(s,a[0],a[1],a[2],a[3]);
    GXSetTevAlphaOp_cached(s,ao[0],ao[1],ao[2],ao[3]&1,ao[3]>>1);
}
'''
    text = (upstream / 'src/game/shim/avdisp_shim.c').read_text()
    start = text.index('static void tev_stage_simple(')
    end = text.index('/* Material setup shared by the static and deformable shape paths:', start)
    selected = text[start:end]
    names = ['tev_stage_simple', 'build_diffuse_layer', 'build_tev_material']
    from adapt_avdisp_shim import adapt as adapt_game
    generated = adapt_game(text)
    material = generated[generated.index('static void tev_stage_simple('):
                         generated.index('/* Material setup shared by the static and deformable shape paths:')]
    code += "\ntypedef int16_t s16;\n#define GCMF_SKIN 8\n#define GCMF_EFFECTIVE 16\n#define GCMF_STITCHING 4\n"
    code += "int smbita_prepared_gma_stage=52; s16 current_stage_id=52;\n"
    for prefix, body in [('ref', selected), ('opt', material)]:
        for name in names:
            body = re.sub(r'\b' + name + r'\b', prefix + '_' + name, body)
        code += body + '\n'
    code += r'''
static unsigned cases;
static int initialize_shape=1;
static void compare(struct GMAModel*m,struct GMAShape*s){
    uintptr_t expected[32][16][8];
    for(unsigned pass=0;pass<2;++pass){
        memset(image,0xA5,sizeof image);s_multi_tc=0;s_post_in_tev=0;s_material_first=1;
        s_ptTexMtx0Loaded=s_ptTexMtx12Loaded=s_rampInit=0;
        if(!pass)ref_build_tev_material(m,s);
        else {
            if(initialize_shape) prepare_gma_shape(m,s);
            opt_build_tev_material(m,s,prepared_gma_lookup(m,s));
        }
        assert(s_post_in_tev==1 && s_material_first==0);
        if(!pass)memcpy(expected,image,sizeof image);else {
            for(unsigned op=0;op<32;++op)for(unsigned j=0;j<16;++j)for(unsigned k=0;k<8;++k)
                if(expected[op][j][k]!=image[op][j][k]){
                    fprintf(stderr,"material mismatch case=%u flags=%x layers=%u blend=%x op=%u index=%u arg=%u expected=%zu actual=%zu\n",
                        cases,s->flags,s->tevLayerCount,((struct GMATevLayer*)((char*)m+0x40))->blendMode[3],
                        op,j,k,(size_t)expected[op][j][k],(size_t)image[op][j][k]);abort();
                }
        }
    }++cases;
}
int main(void){
    struct {struct GMAModel m;struct GMATevLayer layers[3];}asset={0};
    assert(sizeof asset.m==0x40);asset.m.tevLayerCount=3;
    struct GMAShape shape={0};GXTexObj textures[3]={0};
    shape.materialColor=(GXColor){43,92,185,255};shape.ambientColor=(GXColor){20,50,100,255};
    for(unsigned j=0;j<3;++j){shape.tevLayerIdxs[j]=j;asset.layers[j].texObj=textures+j;}
    for(unsigned blend=0;blend<256;++blend)for(unsigned flags=0;flags<8;++flags)
    for(unsigned layers=0;layers<4;++layers){
        shape.flags=(flags&1)|((flags&2)?SHAPE_FLAG_VERT_COLORS:0)|((flags&4)?8:0);
        shape.alpha=(blend&1)?255:99;shape.tevLayerCount=layers;
        s_materialAlpha=(blend&2)?1.0f:0.4f;
        s_postMult[0]=(blend&4)?0.7f:1.0f;s_postAdd[1]=(blend&8)?0.2f:0.0f;
        for(unsigned j=0;j<3;++j)asset.layers[j].blendMode[3]=blend;
        compare(&asset.m,&shape);
    }
    for(unsigned flags=0;flags<4;++flags){
        shape.flags=SHAPE_FLAG_SIMPLE_MATERIAL|(flags&1)|((flags&2)?SHAPE_FLAG_VERT_COLORS:0);
        compare(&asset.m,&shape);
    }
    unsigned special[]={TEV_LAYER_ALPHA_BLEND,TEV_LAYER_TYPE3,TEV_LAYER_VIEW_SPECULAR,
                        TEV_LAYER_WORLD_SPECULAR,TEV_LAYER_WORLD_SPECULAR2};
    shape.flags=0;shape.tevLayerCount=2;
    for(unsigned i=0;i<5;++i){asset.layers[0].flags=special[i];compare(&asset.m,&shape);}
    assert(smbita_prepared_gma_hits == 20 * 8 * 3);
    asset.layers[0].flags=0; shape.tevLayerCount=1; asset.layers[0].blendMode[3]=0;
    prepare_gma_shape(&asset.m,&shape);
    assert(prepared_gma_lookup(&asset.m,&shape));
    initialize_shape=0;
    asset.layers[0].texObj=textures+2; asset.layers[0].flags=0x20000u;
    s_lightMask=37; s_ambient[0]=0.55f; shape.materialColor.b=29;
    compare(&asset.m,&shape);
    assert(smbita_prepared_gma_hits == 20 * 8 * 3 + 1);
    asset.layers[0].blendMode[3]=5; assert(!prepared_gma_lookup(&asset.m,&shape));
    asset.layers[0].blendMode[3]=0; s_custom_material_cb=&shape;
    assert(!prepared_gma_lookup(&asset.m,&shape));
    s_custom_material_cb=NULL; asset.layers[0].flags=TEV_LAYER_VIEW_SPECULAR;
    assert(!prepared_gma_lookup(&asset.m,&shape));
    asset.layers[0].flags=0; current_stage_id=14; assert(!prepared_gma_lookup(&asset.m,&shape));
    printf("native materials: %u complete upstream state comparisons, all blend bytes, alpha/color changes and special layers passed\n",cases);
}
'''
    compile_run(folder, 'native-materials', code)


def matrix_check(folder, upstream):
    text = (upstream / 'src/render/gx_core.c').read_text()
    optimized = adapt_core(text)
    code = '''#include <assert.h>\n#include <stdint.h>\n#include <stdio.h>\n#include <string.h>\n
typedef float Mtx[3][4];typedef float Mtx44[4][4];
unsigned g_smbita_projection_serial=1;
typedef struct {Mtx44 projection_matrix;Mtx modelview_matrices[32],texture_matrices[16];
int current_mtx_idx,current_tex_coord_gen[8];} GxCore;
typedef struct {float proj[16],mv[16],texmtx[8][16];} Constants;
static Constants expected,actual;
'''
    for name in ['mtx34_to_gl', 'mtx44_to_gl']:
        a, _, b = function_span(text, name)
        code += text[a:b] + '\n'
    a, _, b = function_span(text, 'gx_build_matrices')
    code += text[a:b].replace('gx_build_matrices', 'reference').replace('s_dc', 'expected') + '\n'
    a = optimized.index('static struct {\n    unsigned valid, identity;\n    Mtx44 projection;')
    _, _, b = function_span(optimized, 'gx_build_matrices')
    code += optimized[a:b].replace('s_dc', 'actual') + '\n'
    code += r'''
static uint32_t random_value=13;
static unsigned next(void){random_value=random_value*1664525u+1013904223u;return random_value;}
int main(void){
    GxCore g={0};
    for(unsigned frame=0;frame<12000;++frame){
        unsigned slot=next()%32,r=next()%3,c=next()%4;
        g.modelview_matrices[slot][r][c]=(float)(int)next()/65536;
        if(frame%4==0)g.current_mtx_idx=(int)(next()%35)-1;
        if(frame%3==0)g.projection_matrix[r][c]=(float)(int)next()/65536;
        unsigned tex=next()%16;g.texture_matrices[tex][r][c]=(float)(int)next()/65536;
        g.current_tex_coord_gen[next()%8]=(int)(next()%70);
        if(frame%1000==0){s_smbita_matrices.valid=0;memset(&actual,0,sizeof actual);}
        reference(&g);gx_build_matrices(&g);assert(!memcmp(&expected,&actual,sizeof actual));
    }
    assert(g_smbita_matrix_reused>50000);
    printf("native matrices: 12000 changing/unchanged draws and renderer resets bit-identical; %u conversions avoided\n",g_smbita_matrix_reused);
}
'''
    compile_run(folder, 'native-matrices', code)


def uniform_check(folder, upstream):
    header=(upstream/'src/render/gx_gpu.h').read_text()
    begin=header.index('typedef struct {')
    end=header.index('} GxTevConsts;')+len('} GxTevConsts;')
    implementation=(ROOT/'src/gx_uniform_plan.inc').read_text()
    implementation=implementation[:implementation.index('static void vertex_uniform_plan(')]
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum {SCE_GXM_PARAMETER_TYPE_F32,SCE_GXM_PARAMETER_TYPE_F16};
typedef struct {unsigned type,index,stride;} SceGxmProgramParameter;
typedef struct {unsigned words;} SceGxmProgram;
typedef struct {int w,h;} GxmTexture;
static unsigned sceGxmProgramGetDefaultUniformBufferSize(const SceGxmProgram*p){return p->words * sizeof(float);}
static unsigned sceGxmProgramParameterGetResourceIndex(const SceGxmProgramParameter*p){return p->index;}
static unsigned sceGxmProgramParameterGetType(const SceGxmProgramParameter*p){return p->type;}
static int sceGxmSetUniformDataF(void*b,const SceGxmProgramParameter*p,unsigned off,unsigned n,const float*v){
    assert(off==0);
    for(unsigned i=0;i<n;++i){
        if(p->type==SCE_GXM_PARAMETER_TYPE_F32)memcpy((char*)b+p->index*4+i*p->stride,v+i,4);
        else {uint32_t bits;memcpy(&bits,v+i,4);uint16_t packed=bits>>16;memcpy((char*)b+p->index*4+i*2,&packed,2);}
    }return 0;
}
#include "gx_uniform_plan.h"
'''+ '#include "gx_alpha.h"\n'+implementation+r'''
static uint32_t random_bits=31;
static float value(void){random_bits=random_bits*1664525u+1013904223u;return (float)(int)random_bits/65536;}
int main(void){
    SceGxmProgram program={1024};
    SceGxmProgramParameter params[8]={{0,4,4},{0,40,4},{0,100,4},{0,140,4},{1,180,2},{0,200,8},{0,300,4},{0,380,4}};
    UniformPlan plan={0};
    uniform_plan_add(&plan,&program,params,UNIFORM_DRAW,offsetof(GxDrawConsts,proj),16);
    uniform_plan_add(&plan,&program,params+1,UNIFORM_TEV,offsetof(GxTevConsts,lcol),32);
    uniform_plan_add(&plan,&program,params+2,UNIFORM_ALPHA_REFS,0,2);
    uniform_plan_add(&plan,&program,params+3,UNIFORM_TEXTURE_SIZE,2,2);
    uniform_plan_add(&plan,&program,params+4,UNIFORM_TEV,offsetof(GxTevConsts,mat),4);
    uniform_plan_add(&plan,&program,params+5,UNIFORM_DRAW,offsetof(GxDrawConsts,nrm),16);
    uniform_plan_add(&plan,&program,params+6,UNIFORM_DRAW,offsetof(GxDrawConsts,texmtx),64);
    uniform_plan_add(&plan,&program,params+7,UNIFORM_ALPHA_THRESHOLD,0,2);
    assert(plan.count==8);
    assert(plan.copy[0].fast && plan.copy[1].fast && plan.copy[2].fast && plan.copy[3].fast);
    assert(!plan.copy[4].fast && !plan.copy[5].fast && !plan.copy[6].fast);
    unsigned char expected[4160],actual[4160];GxDrawConsts d;GxTevConsts t;
    GxmTexture texture={256,128},*textures[8]={0};
    for(unsigned run=0;run<4000;++run){
        float v;
        for(unsigned j=0;j<sizeof d;j+=4){v=value();memcpy((char*)&d+j,&v,4);}
        for(unsigned j=0;j<sizeof t;j+=4){v=value();memcpy((char*)&t+j,&v,4);}
        d.mode[0]=1;d.mode[1]=0;d.acmp[0]=GX_GREATER;d.acmp[1]=GX_LEQUAL;d.acmp[2]=0;
        d.acmp[3]=0xff00|((run*11)&255);textures[2]=(run&1)?&texture:NULL;
        texture.w=16+(run%1024);texture.h=8+(run%512);
        memset(expected,0xA5,sizeof expected);memset(actual,0xA5,sizeof actual);
        float refs[2]={(float)(d.acmp[3]&255),(float)((d.acmp[3]>>8)&255)};
        float size[2]={textures[2]?(float)texture.w:1.0f,textures[2]?(float)texture.h:1.0f};
        sceGxmSetUniformDataF(expected,params,0,16,d.proj);
        sceGxmSetUniformDataF(expected,params+1,0,32,t.lcol[0]);
        sceGxmSetUniformDataF(expected,params+2,0,2,refs);
        sceGxmSetUniformDataF(expected,params+3,0,2,size);
        sceGxmSetUniformDataF(expected,params+4,0,4,t.mat);
        sceGxmSetUniformDataF(expected,params+5,0,16,d.nrm);
        sceGxmSetUniformDataF(expected,params+6,0,64,d.texmtx[0]);
        float threshold[2]={smbita_gx_alpha_threshold(&d),0};
        sceGxmSetUniformDataF(expected,params+7,0,2,threshold);
        uniform_plan_upload(&plan,actual,&d,&t,textures);
        assert(!memcmp(expected,actual,sizeof expected));
    }
    assert(uniform_fast_uploads==20000 && uniform_api_uploads==12000);
    puts("native uniforms: 4000 complete buffer comparisons, matrices, arrays, changing alpha/texture sizes, half/strided/oversized fallback and guard bytes passed");
}
'''
    compile_run(folder,'native-uniforms',code,('-I',str(upstream/'src/render'),'-I',str(upstream/'include'),ROOT/'src/gx_alpha.c'))


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    args=p.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    material_check(args.output,args.upstream)
    check_state(args.output,args.upstream,native=True)
    matrix_check(args.output,args.upstream)
    uniform_check(args.output,args.upstream)
