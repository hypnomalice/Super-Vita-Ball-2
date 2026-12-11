#!/usr/bin/env python3
"""Check actual simple-pipeline shader inputs and deferred 3D state."""
import argparse
from pathlib import Path
from adapt_gx_core import adapt
from check_cached_draws import compile_run
from check_draw_reuse import definitions

def check(pc,out):
    core=adapt((pc/'src/render/gx_core.c').read_text())
    # LP64 host uint64_t is unsigned long; ARM/newlib uses unsigned long long.
    # Normalise only the unused pacing declaration for this host harness.
    core=core.replace('extern unsigned long long platform_get_time_ns(void);','extern uint64_t platform_get_time_ns(void);')
    (out/'core.c').write_text(core)
    header=(Path(__file__).resolve().parents[1]/'src/gx_cg_gen.h').read_text()
    types=header[header.index('typedef struct GxVertKey'):header.index('uint64_t smbita_cg_hash_bytes')]
    _,keys=definitions(pc)
    code='#include <assert.h>\n#include <stddef.h>\n#include <stdint.h>\n#define SMBITA_HOST_TEST_UI_EYE 1\n#include "core.c"\n'+types+keys+r'''
long g_mtx_trace;int g_perf_on;double g_perf_t[PERF_T_COUNT];long long g_perf_c[PERF_C_COUNT];
uint64_t perf_now(void){return 0;}double perf_ms(uint64_t a,uint64_t b){return 0;}
static unsigned submitted,reservations,state_calls,draw_count[16],draw_tex[16];static float observed_mv[16],leased[256*16];
static int backend_state,draw_state,observed_tev_color;
static float first_red,second_red,first_x,second_x;
static void record_draw(const GxDrawCall *d){assert(submitted<16);draw_count[submitted]=d->nverts;draw_tex[submitted]=d->dc->mode[2];++submitted;draw_state=backend_state;memcpy(observed_mv,d->dc->mv,sizeof observed_mv);
 observed_tev_color=d->tc->cin[0][2];
 if(d->nverts>=8){first_red=d->verts[6];second_red=d->verts[4*16+6];first_x=d->verts[0];second_x=d->verts[4*16];}
}
static void blend(int t,int s,int d,int op){++state_calls;backend_state=t;}
static void depth(int c,int f,int u){++state_calls;backend_state=f;}
static void cull(int mode){++state_calls;backend_state=mode;}
static const GxGpu gpu={.draw=record_draw,.set_blend=blend,.set_depth=depth,.set_cull=cull};
float *smbita_gxm_stream_reserve(unsigned count){assert(!g_core->vertex_count);++reservations;return leased;}
static uint32_t seed=3;
static uint32_t value(void){seed=seed*1664525u+1013904223u;return seed;}
static float scalar(void){return (float)(int32_t)value()/1048576.0f;}
int main(void) {
 GxCore gl={0};g_core=&gl;
 for(unsigned run=0;run<4000;++run) {
  memset(&s_smbita_matrices,0,sizeof s_smbita_matrices);
  float *m=(float *)gl.modelview_matrices;
  for(unsigned i=0;i<32*12;++i)m[i]=scalar();
  for(unsigned i=0;i<16;++i)((float *)gl.projection_matrix)[i]=scalar();
  for(unsigned i=0;i<16*12;++i)((float *)gl.texture_matrices)[i]=scalar();
  gl.current_mtx_idx=(int)(value()%36)-2;gl.projection_type=run&1;
  gl.ui_tev=1;gl.batch_has_texcoord=(run>>1)&1;
  gl.current_alpha_compare=(run>>2)&1;gl.current_alpha_comp0=value()%8;gl.current_alpha_comp1=value()%8;
  gl.current_alpha_ref0=value();gl.current_alpha_ref1=value();gl.current_alpha_op=value()%4;
  s_gx.mode=(run>>3)&1;s_gx.dirty=1;s_gx.n_stages=1;
  for(unsigned i=0;i<2;++i){s_gx.chan_enable[i]=0;s_gx.chan_matsrc[i]=1;}
  for(unsigned i=0;i<8;++i) {
   gl.bound_textures[i]=(void *)(uintptr_t)(value()&1);gl.current_tex_coord_gen[i]=value()%70;
   s_tg_src[i]=value()%7;s_tg_func[i]=value()%2;s_tg_norm[i]=value()%2;
   s_tg_post[i]=(value()&1)?125:64+3*(value()%20);
  }
  s_fog_type=value()%16;s_fog_on=value()%2;s_fog_shape_off=value()%2;
  s_fog_start=scalar();s_fog_end=scalar();for(unsigned i=0;i<4;++i)s_fog_color[i]=scalar();
  s_multi_tc=value()%2;s_ui_eff=gx_ui_tev_eff(&gl);
  /* Force simple eligibility: untextured UI with configured GX intentionally
   * retains the full TEV route, exactly as the original does. */
  if(!smbita_ui_simple_draw(&gl)) {s_gx.mode=0;s_ui_eff=gx_ui_tev_eff(&gl);}
  memset(&s_dc,0xA5,sizeof s_dc);
  gx_build_matrices(&gl);gxfx_build(&gl);tex_ext_build(&gl);
  s_dc.mode[1]=s_ui_eff;s_dc.mode[2]=gl.batch_has_texcoord && gl.bound_textures[0];
  GxDrawConsts expected=s_dc;GxTevConsts expected_tev=s_tevc;
  GxDrawCall d={0};d.dc=&expected;d.tc=&expected_tev;d.depth_clamp=gl.projection_type;
  GxFragKey ef;GxVertKey ev;unsigned tc=smbita_cg_make_frag_key(&d,&ef);smbita_cg_make_vert_key(&d,tc,&ev);
  memset(&s_dc,0xA5,sizeof s_dc);memset(&s_smbita_matrices,0,sizeof s_smbita_matrices);
  memset(&s_tevc,0xCD,sizeof s_tevc);GxTevConsts untouched=s_tevc;s_gx.dirty=1;
  smbita_ui_build_constants(&gl);
  assert(s_gx.dirty && !memcmp(&s_tevc,&untouched,sizeof untouched));
  s_dc.mode[1]=s_ui_eff;s_dc.mode[2]=gl.batch_has_texcoord && gl.bound_textures[0];
  d.dc=&s_dc;d.tc=&s_tevc;GxFragKey af;GxVertKey av;
  tc=smbita_cg_make_frag_key(&d,&af);smbita_cg_make_vert_key(&d,tc,&av);
  assert(!memcmp(&ef,&af,sizeof ef) && !memcmp(&ev,&av,sizeof ev));
  assert(!memcmp(expected.proj,s_dc.proj,sizeof expected.proj));
  assert(!memcmp(expected.mv,s_dc.mv,sizeof expected.mv));
  assert(!memcmp(expected.acmp,s_dc.acmp,sizeof expected.acmp));
  assert(!memcmp(expected.fog,s_dc.fog,sizeof expected.fog));
  assert(!memcmp(expected.fog_color,s_dc.fog_color,sizeof expected.fog_color));
  if(tc&1)assert(!memcmp(expected.texmtx[0],s_dc.texmtx[0],sizeof expected.texmtx[0]));
  /* Returning to 3D must consume pending owner state, not stale UI leftovers. */
  s_ui_eff=0;s_gx.mode=1;gx_build_matrices(&gl);gxfx_build(&gl);tex_ext_build(&gl);
  assert(!s_gx.dirty && s_dc.mode[0]==1);
  for(unsigned i=0;i<2;++i)for(unsigned j=0;j<4;++j)
   assert(s_tevc.chan[i][j]==((int[4]){s_gx.chan_enable[i],s_gx.chan_matsrc[i],s_gx.chan_ambsrc[i],s_gx.chan_mask[i]})[j]);
 }
 /* Exact owner guards retain pending quads; real changes flush old matrices. */
 memset(&gl,0,sizeof gl);g_gpu=&gpu;s_gx.mode=0;s_gx.dirty=1;
 static float vertices[8*16];gl.vertex_buffer=vertices;gl.projection_type=1;
 gl.current_prim_type=0x80;gl.vertex_count=4;
 s_smbita_ui_quad_batch=1;
 Mtx identity={{1,0,0,0},{0,1,0,0},{0,0,1,0}},changed={{1,0,0,7},{0,1,0,0},{0,0,1,0}};
 memcpy(gl.modelview_matrices[0],identity,sizeof identity);
 core_load_modelview_matrix(&gl,identity,0);assert(!submitted && gl.vertex_count==4);
 core_load_modelview_matrix(&gl,changed,0);assert(submitted==1 && observed_mv[12]==0 && !gl.vertex_count);
 gl.vertex_count=4;s_smbita_ui_quad_batch=1;memcpy(gl.texture_matrices[0],identity,sizeof identity);
 core_load_texture_matrix(&gl,identity,0);assert(submitted==1 && gl.vertex_count==4);
 core_load_texture_matrix(&gl,changed,0);assert(submitted==2 && observed_mv[12]==7 && !gl.vertex_count);
 /* The CPU-ring lease is limited to actual 3D, outside display-list capture. */
 assert(!smbita_gx_dynamic_alloc(8));s_gx.mode=1;gl.projection_type=0;gl.ui_tev=1;
 assert(!smbita_gx_dynamic_alloc(8));gl.ui_tev=0;
 s_dl_batch=1;assert(!smbita_gx_dynamic_alloc(8));s_dl_batch=0;
 s_dl_ext_verts=vertices;assert(!smbita_gx_dynamic_alloc(8));s_dl_ext_verts=NULL;
 assert(!smbita_gx_dynamic_alloc(0) && !smbita_gx_dynamic_alloc(MAX_BATCH_VERTS+1));
 gl.vertex_count=4;assert(smbita_gx_dynamic_alloc(8)==leased && reservations==1 && submitted==3);
 s_gx.mode=0;gl.projection_type=1;backend_state=0;gl.vertex_count=4;s_smbita_ui_quad_batch=1;
 core_set_blend_mode(&gl,0,0,0,0);assert(submitted==3 && !state_calls && gl.vertex_count==4);
 core_set_blend_mode(&gl,1,4,5,0);assert(submitted==4 && state_calls==1 && draw_state==0 && backend_state==1);
 gl.vertex_count=4;backend_state=0;s_smbita_ui_quad_batch=1;
 core_set_z_mode(&gl,0,0,0);assert(submitted==4 && state_calls==1 && gl.vertex_count==4);
 core_set_z_mode(&gl,1,3,1);assert(submitted==5 && state_calls==2 && draw_state==0 && backend_state==3);
 gl.vertex_count=4;backend_state=0;s_smbita_ui_quad_batch=1;
 core_set_cull_mode(&gl,0);assert(submitted==5 && state_calls==2 && gl.vertex_count==4);
 core_set_cull_mode(&gl,2);assert(submitted==6 && state_calls==3 && draw_state==0 && backend_state==2);
 TexRec record={0};GXTexObj object={0},other_object={0};s_tr=&record;s_ntr=1;s_tex_frame=93;
 record.gen=7;record.handle=leased;object.tex_id=1;object.tex_gen=7;other_object=object;
 gl.bound_textures[0]=leased;
 assert(smbita_same_texture_binding(&gl,0,&object) && record.last_used==93 && s_bound_obj[0]==&object);
 assert(smbita_same_texture_binding(&gl,0,&other_object) && s_bound_obj[0]==&other_object);
 object.tex_gen=9;assert(!smbita_same_texture_binding(&gl,0,&object));object.tex_gen=7;
 object.tex_id=TC_ID_BASE;assert(!smbita_same_texture_binding(&gl,0,&object));object.tex_id=1;
 gl.bound_textures[0]=NULL;assert(!smbita_same_texture_binding(&gl,0,&object));
 assert(smbita_same_texture_binding(&gl,0,NULL) && !s_bound_obj[0]);
 /* Two known textured packets merge, while raw no-UV geometry is isolated. */
 submitted=0;gl.bound_textures[0]=leased;gl.vertex_count=0;s_smbita_ui_quad_batch=0;
 const float points[4][2]={{0,0},{1,0},{1,1},{0,1}},uv[4][2]={{0,0},{1,0},{1,1},{0,1}};
 smbita_gx_ui_quad(points,uv,0);smbita_gx_ui_quad(points,uv,0);
 assert(!submitted && gl.vertex_count==8);
 GXBegin(0x80,7,4);for(unsigned i=0;i<4;++i)GXPosition3f32(points[i][0],points[i][1],0);GXEnd();
 assert(submitted==1 && draw_count[0]==8 && draw_tex[0]==1);
 smbita_gx_ui_quad(points,uv,0);gx_flush_pending(&gl);
 assert(submitted==3 && draw_count[1]==4 && draw_tex[1]==0 && draw_count[2]==4 && draw_tex[2]==1);
 /* Matrix changes between eligible quads are consumed on emission. Draw
  * both with identity, then restore the live transform for raw geometry. */
 gl.ui_tev=1;s_tg_src[0]=4;
 core_load_modelview_matrix(&gl,identity,0);
 smbita_gx_ui_quad(points,uv,0);
 core_load_modelview_matrix(&gl,changed,0);
 smbita_gx_ui_quad(points,uv,0);
 assert(submitted==3 && gl.vertex_count==8 && s_smbita_ui_quad_batch==2);
 gx_flush_pending(&gl);
 assert(submitted==4 && observed_mv[12]==0 && first_x==0 && second_x==7);
 GXBegin(0x80,7,4);for(unsigned i=0;i<4;++i)GXPosition3f32(points[i][0],points[i][1],0);GXEnd();
 gx_flush_pending(&gl);
 assert(submitted==5 && observed_mv[12]==7);
 submitted=3;
 gl.projection_type=0;gl.ui_tev=0;s_gx.mode=1;
 GXSetTevColorIn(0,15,8,14,15);
 smbita_gx_lava_embers(1);
 for(unsigned q=0;q<2;++q){
  GXBegin(0x80,0,4);
  for(unsigned i=0;i<4;++i){GXPosition3f32(points[i][0],points[i][1],-1);GXColor4u8(q?128:255,0,0,255);GXTexCoord2f32(uv[i][0],uv[i][1]);}
 }
 assert(submitted==3);
 smbita_gx_lava_embers(0);
 assert(submitted==4&&draw_count[3]==8&&observed_tev_color==10);
 assert(first_red==1.0f&&second_red>0.501f&&second_red<0.503f);
 GXBegin(0x80,0,4);
 for(unsigned i=0;i<4;++i)GXPosition3f32(points[i][0],points[i][1],-1);
 gx_flush_pending(&gl);
 assert(submitted==5&&observed_tev_color==14);
 puts("UI constants: 4000 actual shader-key/observable-uniform comparisons, fog/alpha/texgen combinations, and preserved pending 3D state passed");
 puts("Actual matrix owners: redundant writes preserve pending quads; changed writes flush old state. Direct-ring lease rejects UI/capture/invalid inputs and drains pending geometry before allocation");
 puts("Blend/depth/cull owners: identical writes preserve pending geometry; changes flush before backend mutation");
 puts("Texture binding: exact current record generation/handle keeps batches and usage/object tracking; stale, changed and EFB identities retain resolution/flush path");
 puts("Textured UI packets coalesce; raw no-UV quads and all unknown streams retain distinct batch boundaries");
}
'''
    compile_run(out,'ui-constants',code,['-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-I',str(pc/'src/render'),'-I',str(pc/'include'),'-lm'])

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.pc,a.output)
