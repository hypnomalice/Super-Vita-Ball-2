#!/usr/bin/env python3
"""Exercise actual prepared bounds, cache ownership and animated strip emission."""
import argparse
from pathlib import Path
from check_cached_draws import ROOT,compile_run
from check_draw_reuse import function

FIXTURE=r'''
struct GMAModel {uint32_t magic,flags;float center[3],radius;uint16_t tevLayerCount,opaqueShapeCount,translucentShapeCount;uint8_t mtxCount,pad;uint32_t headerSize;uint8_t rest[28];};
struct GMAShape {uint32_t flags;uint8_t colors[14],tevLayerCount,dispListFlags,unk14,unk15;uint16_t tevLayerIdxs[3];uint32_t vtxAttrs;uint8_t mtxIndices[8];uint32_t dispListSizes[2];float origin[3];uint32_t pad,blendFactors;uint8_t rest[28];};
struct GMAExtraDispLists {uint8_t indices[8];uint32_t dispListSizes[2];uint8_t rest[16];};
#define GCMF_STITCHING 4u
#define GCMF_SKIN 8u
#define GCMF_EFFECTIVE 16u
'''

def check(pc,out):
    from adapt_gx_core import adapt
    from adapt_avdisp_shim import adapt as avdisp
    from adapt_scene_packets import CORE
    original=(pc/'src/render/gx_core.c').read_text();core=adapt(original)
    shim=(pc/'src/game/shim/avdisp_shim.c').read_text();generated=avdisp(shim)
    assert generated.index('smbita_scene_model_packet(model):NULL')<generated.index('    material_begin_model(model);',generated.index('static void draw_model('))
    assert generated.count('smbita_scene_cache_invalidate();')==2
    assert '(!s_custom_material_cb && !s_avdisp_flag_320 && !g_mtx_trace)' in generated
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "gx_bounds.h"
typedef uint8_t u8;typedef uint16_t u16;typedef uint32_t u32;typedef int16_t s16;
#define POS_S16_SCALE (1.0f/8192.0f)
'''+FIXTURE
    for name in ('rd_u16','rd_s16','rd_f32'):code+=function(shim,name)+'\n'
    code+='#include "gx_scene_packets.h"\n'
    code+=r'''
typedef float Mtx[3][4];typedef float Mtx44[4][4];
typedef struct {Mtx44 projection_matrix;Mtx modelview_matrices[32],texture_matrices[16];int current_mtx_idx,current_tex_coord_gen[8],projection_type;}GxCore;
static GxCore *g_core;
static struct {float proj[16],mv[16],texmtx[8][16];}s_dc;
unsigned g_smbita_projection_serial=1;
'''
    for name in ('mtx34_to_gl','mtx44_to_gl'):code+=function(original,name)+'\n'
    a=core.index('static struct {\n    unsigned valid, identity;\n    Mtx44 projection;')
    end=core.index('static void gx_build_matrices(',a)
    code+=core[a:end]+function(CORE,'smbita_scene_bounds_test')+function(CORE,'smbita_gx_scene_visible')+function(CORE,'smbita_gx_scene_classify')
    code+=r'''
#define GCMF_16BIT 1u
#define AVDISP_MTX_SLOTS 4
struct GMAEntry {struct GMAModel *model;const char *name;};
struct GMA {unsigned numModels;struct GMAEntry *modelEntries;};
struct GMA *init_common_gma,*stage_gma,*g_bg_gma;
long g_mtx_trace;
static void *s_custom_material_cb;
static unsigned s_avdisp_flag_320;
static float s_materialAlpha=1,s_postMult[4]={1,1,1,1},s_postAdd[4],s_ambient[3],s_custom_tex_mtx[3][4];
static unsigned s_lightMask,s_avdisp_mode_374;
static int s_custom_tex_mtx_on,s_lightAttnFn;
#define SHAPE_FLAG_CUSTOM_BLEND_SRC (1u<<8)
#define SHAPE_FLAG_CUSTOM_BLEND_DST (1u<<9)
#define SHAPE_FLAG_DOUBLE_SIDED (1u<<5)
#define CULL_NONE 0
#define CULL_FRONT 1
#define CULL_BACK 2
struct DrawColor {unsigned char rgba[4];};
static unsigned joined_calls;
static int bind_shape_material(struct GMAModel *m,struct GMAShape *s,struct DrawColor *c){return 1;}
static void parse_disp_list(const struct GMAModel *model,const u8 *dl,u32 n,u32 attrs,const struct DrawColor *c,int tex){++joined_calls;}
static int cull;
static void GXSetCullMode_cached(int mode){cull=mode;}
static int static_cull(int list){return list ? CULL_BACK : CULL_FRONT;}
static void render_end_frame(void){}
#include "gx_shape_join.inc"
#include "gx_face_join.inc"
static int s_multi_tc,s_texgen_touched,s_material_first,material_calls,shape_calls,deform_calls,skin_calls;
static float s_gx_slot_mtx[4][12],s_transform_mtx[4][12],s_matrix[12];static float *s_mtx_slot[4]={s_matrix,s_matrix,s_matrix,s_matrix};
static void *s_custom_material_cb_peek(void){return s_custom_material_cb;}
static unsigned s_avdisp_flag_peek(void){return s_avdisp_flag_320;}
static void material_begin_model(struct GMAModel *m){++material_calls;}
static void material_begin_model_blend(struct GMAShape *s){}
static void skin_transform(u8*p){++skin_calls;}
static void draw_deformable_model(struct GMAModel*m,u8*p,int a,int b){++deform_calls;}
static void stitch_bind_shape_mtxs(const u8*p){}
static void mtx_concat34(const float*a,const float*b,float*c){}
static void gx_set_multi_texcoord(int n){}
static void GXSetTexCoordGen2(int a,int b,int c,int d,int e,int f){}
'''+function(shim,'next_shape')+'\n'+generated[
        generated.index('#include "gx_shadow_bounds.h"'):
        generated.index('const void *g_smbita_native_shape;')
    ]+r'''
static struct GMAShape *draw_shape(struct GMAModel*m,struct GMAShape*s,const SmbitaShapePacket*p,int opaque,int parent_inside){++shape_calls;return next_shape(s);}
'''+function(generated,'draw_model')
    code+=r'''
static void be16(u8*p,unsigned x){p[0]=x>>8;p[1]=x;}
static void bef(u8*p,float x){uint32_t b;memcpy(&b,&x,4);p[0]=b>>24;p[1]=b>>16;p[2]=b>>8;p[3]=b;}
static struct GMAShape *shape(u8 *p,int compressed,float x){
 struct GMAShape *s=(struct GMAShape *)p;memset(s,0,0x60);s->vtxAttrs=1u<<9;s->dispListFlags=1;
 s->dispListSizes[0]=compressed?32:64;u8 *dl=p+0x60;memset(dl,0,s->dispListSizes[0]);dl[0]=0x98+compressed;be16(dl+1,4);
 for(unsigned i=0;i<4;++i){float v[3]={x+(i&1)*.25f,(i>>1)*.25f,-1};for(unsigned j=0;j<3;++j){if(compressed)be16(dl+3+i*6+j*2,(unsigned)(int)(v[j]*8192));else bef(dl+3+i*12+j*4,v[j]);}}
 return (struct GMAShape *)(p+0x60+s->dispListSizes[0]);
}
int main(void){
 _Static_assert(sizeof(struct GMAShape)==0x60,"shape ABI");_Static_assert(sizeof(struct GMAExtraDispLists)==0x20,"extra ABI");
 struct {struct GMAModel m;u8 bytes[2048];}asset={0};asset.m.magic=0x47434d46;asset.m.headerSize=offsetof(__typeof__(asset),bytes);asset.m.opaqueShapeCount=2;
 struct GMAShape *s0=(struct GMAShape *)asset.bytes,*s1=shape(asset.bytes,0,0);shape((u8*)s1,1,1.5f);
 GxCore gl={0};g_core=&gl;gl.projection_matrix[0][0]=gl.projection_matrix[1][1]=1;gl.projection_matrix[3][2]=-1;
 gl.modelview_matrices[0][0][0]=gl.modelview_matrices[0][1][1]=gl.modelview_matrices[0][2][2]=1;
 assert(!smbita_scene_model_packet(&asset.m));smbita_scene_model_register(&asset.m);
 SmbitaModelPacket *m=smbita_scene_model_packet(&asset.m);assert(m && m->count==2 && m->bounds.valid);
 const SmbitaShapePacket *p=s_scene_shapes+m->first;
 assert(p[0].next==s1 && p[1].bounds.valid && p[1].bounds.lo[0]==1.5f);
 assert(smbita_gx_scene_classify(&p[0].bounds)==2);
 assert(smbita_gx_scene_classify(&p[1].bounds)==0);
 assert(smbita_gx_scene_classify(&m->bounds)==1);
 assert(smbita_gx_scene_visible(&m->bounds) && smbita_gx_scene_visible(&p[0].bounds) && !smbita_gx_scene_visible(&p[1].bounds));
 unsigned serial=g_smbita_view_serial;smbita_gx_scene_visible(&m->bounds);assert(serial==g_smbita_view_serial);
 gl.modelview_matrices[0][0][3]=100;assert(!smbita_gx_scene_visible(&m->bounds) && serial!=g_smbita_view_serial);
 gl.modelview_matrices[0][0][3]=0;gl.projection_matrix[0][2]=10;assert(!smbita_gx_scene_visible(&m->bounds));gl.projection_matrix[0][2]=0;
 gl.projection_type=1;assert(smbita_gx_scene_visible(&m->bounds));gl.projection_type=0;
 assert(smbita_scene_model_packet(&asset.m)==m);s0->colors[0]++;assert(smbita_scene_model_packet(&asset.m)==m);
 unsigned offset_used=s_scene_shape_used;asset.m.headerSize++;assert(!smbita_scene_model_packet(&asset.m));asset.m.headerSize--;
 assert(s_scene_shape_used==offset_used);
 for(unsigned flag=4;flag<=16;flag*=2){asset.m.flags=flag;assert(!smbita_scene_model_packet(&asset.m));}asset.m.flags=0;
 /* Reusing the same model address after init must compute fresh geometry. */
 shape(asset.bytes,0,20);smbita_scene_cache_invalidate();m=smbita_scene_model_packet(&asset.m);assert(m && !smbita_gx_scene_visible(&m->bounds));
 /* Unsupported/invalid input never supplies a rejection proof. */
 s0->vtxAttrs|=1;smbita_scene_cache_invalidate();m=smbita_scene_model_packet(&asset.m);assert(!m->bounds.valid && smbita_gx_scene_visible(&m->bounds));s0->vtxAttrs&=~1u;
 uint32_t nan=0x7fc00000;float n;memcpy(&n,&nan,4);bef(asset.bytes+0x60+3,n);
 smbita_scene_cache_invalidate();m=smbita_scene_model_packet(&asset.m);assert(!m->bounds.valid);
 shape(asset.bytes,0,0);asset.bytes[0x60]=0xa8;smbita_scene_cache_invalidate();m=smbita_scene_model_packet(&asset.m);assert(!m->bounds.valid);
 shape(asset.bytes,0,0);smbita_scene_cache_invalidate();s_scene_shape_used=SCENE_SHAPES;assert(!smbita_scene_model_packet(&asset.m));smbita_scene_cache_invalidate();
 u32 indices[]={3,0,64,128,4,0,128,64,192};s_scene_deform_owner=&asset.m;
 const SmbitaTopology *t=smbita_scene_topology(indices,9,0);assert(t && t->count==10);assert(smbita_scene_topology(indices,9,0)==t);
 assert(s_scene_offsets[t->first+3]==128 && s_scene_offsets[t->first+4]==128 && s_scene_offsets[t->first+5]==0);
 u32 invalid[]={0},bad[]={7,0};assert(!smbita_scene_topology(invalid,1,0) && !smbita_scene_topology(bad,2,0));
 smbita_scene_cache_invalidate();assert(!smbita_scene_topology(indices,9,0));s_scene_deform_owner=&asset.m;
 s_scene_offset_used=SCENE_OFFSETS;assert(!smbita_scene_topology(indices,9,0));smbita_scene_cache_invalidate();
 smbita_scene_model_forget(&asset.m);assert(!smbita_scene_model_packet(&asset.m));
 /* Compile the actual model entry point: offscreen ordinary geometry skips
  * material work, but callbacks, traces and animation must execute it. */
 shape(asset.bytes,0,0);shape((u8*)s1,1,1.5f);smbita_scene_model_register(&asset.m);
 gl.modelview_matrices[0][0][3]=100;material_calls=shape_calls=0;
 asset.m.flags=0x60;draw_model(&asset.m,1,1);assert(!material_calls && !shape_calls && !(asset.m.flags&0x60));
 s_custom_material_cb=(void*)1;draw_model(&asset.m,1,1);assert(material_calls==1 && shape_calls==2);s_custom_material_cb=NULL;
 s_avdisp_flag_320=1;draw_model(&asset.m,1,1);assert(material_calls==2 && shape_calls==4);s_avdisp_flag_320=0;
 asset.m.flags=GCMF_STITCHING;draw_model(&asset.m,1,1);assert(material_calls==3 && shape_calls==6);
 asset.m.flags=GCMF_SKIN;draw_model(&asset.m,1,1);assert(material_calls==4 && deform_calls==1 && skin_calls==1 && !s_scene_deform_owner);
 asset.m.flags=0;g_mtx_trace=1;draw_model(&asset.m,1,1);assert(material_calls==5 && shape_calls==8);g_mtx_trace=0;
 g_mtx_trace=0;gl.modelview_matrices[0][0][3]=0;
 s1=shape(asset.bytes,0,0);shape((u8*)s1,0,0.1f);smbita_scene_cache_invalidate();
 draw_model(&asset.m,1,0);assert(joined_calls==1 && g_smbita_join_saved==1);
 s1->colors[0]++;draw_model(&asset.m,1,0);assert(joined_calls==1 && shape_calls==10);
 /* Same material, alternating front/back winding. A reload must discard its
  * prepared stream, and effect-owned backgrounds must bypass this path. */
 smbita_scene_cache_invalidate();
 s0->dispListFlags=3;s0->dispListSizes[1]=s0->dispListSizes[0];
 memcpy(asset.bytes+0x60+s0->dispListSizes[0],asset.bytes+0x60,s0->dispListSizes[0]);
 struct DrawColor color={0};
 assert(smbita_draw_face_pair(&asset.m,s0,&color,1) && cull==CULL_BACK);
 unsigned used=s_join_used;
 assert(smbita_draw_face_pair(&asset.m,s0,&color,1) && used==s_join_used);
 smbita_scene_mark_background(&asset.m);assert(!smbita_draw_face_pair(&asset.m,s0,&color,1));
 smbita_scene_model_forget(&asset.m);assert(!s_join_used && !smbita_draw_face_pair(&asset.m,s0,&color,1));
 puts("Actual model entry: visibility, callback and skinning fallback, opaque geometry joins and live material changes passed");
    SmbitaShadowBounds shadow={.plane={{1,0,0,0},{-1,0,0,1}},.q={0,0,0,1},.count=2};
    SmbitaBounds outside={{1.1f,0,0},{2,1,1},1};
    SmbitaBounds touching={{1,0,0},{2,1,1},1};
    assert(!smbita_shadow_bounds_overlap(&outside,&shadow));
    assert(smbita_shadow_bounds_overlap(&touching,&shadow));
    shadow.q[3]=0;
    assert(smbita_shadow_bounds_overlap(&outside,&shadow));
    puts("Shadow receiver bounds: disjoint rejection, touching and undefined projection fallback passed");
 printf("Scene packets: %zu bytes bounded storage; static F32/S16 bounds, shape traversal, pre-material visibility, camera changes, unsupported guards, colour changes, reloads, archive freeing and cache exhaustion passed\n",sizeof s_scene_shapes+sizeof s_scene_models+sizeof s_scene_topologies+sizeof s_scene_offsets+sizeof s_scene_loaded);
}
'''
    compile_run(out,'scene-packets',code,[ROOT/'src/gx_bounds.c','-ffp-contract=off','-O3','-ffast-math'])
    from check_dynamic_vertices import check as actors
    actors(pc,out,prepared=True)

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('out',type=Path);a=p.parse_args();a.out.mkdir(parents=True,exist_ok=True);check(a.pc,a.out)
