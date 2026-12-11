#!/usr/bin/env python3
"""Exercise actual owner setters, structure commits and shader keys offline."""
import argparse
import re
from pathlib import Path
from adapt_gx_core import adapt
from adapt_draw_reuse import STRUCTURE_PRELUDE, EARLY_HELPER
from check_cached_draws import compile_run, ROOT


def function(source,name):
    match=re.search(r'^(?:static )?[\w *]+\b'+name+r'\([^;]+?\)\s*\{',source,re.M)
    if not match:raise ValueError('Function boundary changed: '+name)
    begin=source.index('{',match.start());end=begin+1;depth=1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    return source[match.start():end]


def definitions(upstream):
    header=(upstream/'src/render/gx_gpu.h').read_text()
    types=header[header.index('enum { GXD_TRIANGLES'):header.index('struct GxDisplayTiming;')]
    header=(ROOT/'src/gx_cg_gen.h').read_text()
    types+=header[header.index('typedef struct GxVertKey'):header.index('uint64_t smbita_cg_hash_bytes')]
    shader=(ROOT/'src/gx_cg_gen.c').read_text()
    keys=shader[shader.index('void smbita_cg_canonical_frag_key('):shader.index('static void emit_chan_light_cg(')]
    return types,keys


def structure_check(folder,upstream):
    original=(upstream/'src/render/gx_core.c').read_text();source=adapt(original)
    types,keys=definitions(upstream)
    core=original[original.index('typedef struct {'):original.index('} GxCore;')+len('} GxCore;')]
    a=original.index('/* layout we keep inside');b=original.index('} s_gx;',a)+len('} s_gx;')
    state=original[a:b]
    a=source.index('static struct {\n    unsigned valid, identity;')
    b=source.index('static void smbita_build_view_matrices(',a)
    matrices=source[a:b]
    names=['gxfx_touch','gxfx_enter','gxfx_leave','gxfx_color4','gxfx_set_tev_op_inputs',
        'gxfx_defaults','gxfx_init_state','gx_ui_tev_eff','gxfx_build','gxfx_swap_bits',
        'gxfx_konst','gxind_build','n_tev_clamped','smbita_gx_configured','smbita_gx_material_begin',
        'gxfx_tev_order','gxfx_tev_cin','gxfx_tev_ain','gxfx_tev_op','gxfx_num_stages',
        'GXSetChanCtrl','GXSetChanMatColor','GXSetChanAmbColor','gxfx_kcolor','gxfx_tev_reg',
        'gxfx_ksel','gxfx_swap_mode','gxfx_swap_table','gxind_reset','GXSetNumIndStages',
        'GXSetIndTexOrder','GXSetIndTexCoordScale','GXSetTevIndirect','GXLoadLightObjImm',
        'gxfx_load_nrm','smbita_gx_tev_stage']
    functions=[function(source,n) for n in names]
    code='''#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
typedef float Mtx[3][4];typedef float Mtx44[4][4];
typedef struct {uint8_t r,g,b,a;} GXColor;
'''+types+core+state+STRUCTURE_PRELUDE+'''
static GxCore core;static GxCore *g_core=&core;
static GxDrawConsts s_dc;static GxTevConsts s_tevc;
static unsigned s_tc_serial=1;static int s_ui_eff;
unsigned g_smbita_gx_state_skips,g_smbita_material_packets;
unsigned g_smbita_projection_serial=1,g_smbita_lighting_serial=1,g_smbita_fog_serial=1;
static void gx_flush_pending(GxCore*gl);
'''+function(source,'mtx34_to_gl')+'\n'+matrices+'\n'
    code+='\n'.join(f[:f.index('{')].strip()+';' for f in functions)+'\n'
    code+='\n'.join(functions)+'\n'+keys+r'''
typedef struct {unsigned serial,tc;GxFragKey f;GxVertKey v;} Draw;
static Draw history[20000];static unsigned draws;
static void gx_flush_pending(GxCore*gl){
    if(!gl->vertex_count)return;
    s_ui_eff=gx_ui_tev_eff(gl);gxfx_build(gl);s_dc.mode[1]=s_ui_eff;
    Draw*r=history+draws++;assert(draws<20000);r->serial=g_smbita_shader_structure_serial;r->tc=s_tc_serial;
    GxDrawCall d={.dc=&s_dc,.tc=&s_tevc,.tc_serial=s_tc_serial};
    uint8_t mask=smbita_cg_make_frag_key(&d,&r->f);smbita_cg_make_vert_key(&d,mask,&r->v);
    gl->vertex_count=0;
}
static void draw(void){core.vertex_count=3;gx_flush_pending(&core);}
static int same_keys(const Draw*a,const Draw*b){return !memcmp(&a->f,&b->f,sizeof a->f)&&!memcmp(&a->v,&b->v,sizeof a->v);}
int main(void){
    gxfx_init_state();core.bound_textures[1]=(void*)1;
    GXSetChanCtrl(4,1,0,0,1,2,2);
    const int ci[4]={15,8,10,15},ai[4]={7,4,5,7},op[4]={0,0,0,1};
    smbita_gx_tev_stage(0,0,1,ci,ai,op,op);gxfx_num_stages(1);draw();
    Draw baseline=history[draws-1];
    for(unsigned i=0;i<2000;++i){
        core.vertex_count=3;GXColor c={(uint8_t)i,(uint8_t)(i*7),100,255};
        GXSetChanMatColor(4,c);GXSetChanAmbColor(4,c);gxfx_tev_reg(1,c);gxfx_kcolor(0,c);
        GxfxLightObj obj={{0}};GxfxLight *l=(GxfxLight*)&obj;l->pos[0]=(float)i;l->color[0]=(uint8_t)i;
        GXLoadLightObjImm(&obj,1);draw();
        Draw*r=history+draws-1;assert(same_keys(&baseline,r));assert(r->serial==baseline.serial);
        assert(r->tc>baseline.tc);
    }
    unsigned key_changes=0;
    for(unsigned i=0;i<3000;++i){
        draw();Draw old=history[draws-1];unsigned before=draws;core.vertex_count=3;
        switch(i%16){
        case 0:GXSetChanCtrl(4,1,i&1,(i>>1)&1,1+(i%3),i%3,(i>>2)%3);break;
        case 1:gxfx_tev_order(0,i%3,1+i%2,4);break;
        case 2:gxfx_tev_cin(0,15,8,i%13,15);break;
        case 3:gxfx_tev_ain(0,7,4,i%7,7);break;
        case 4:gxfx_tev_op(s_gx.cop,0,i%2,i%3,(i>>2)%4,1,i%4);break;
        case 5:gxfx_num_stages(1+i%3);break;
        case 6:gxfx_swap_mode(0,i%4,(i>>2)%4);break;
        case 7:gxfx_swap_table(0,i%4,(i+1)%4,(i+2)%4,(i+3)%4);break;
        case 8:GXSetNumIndStages(1+i%3);break;
        case 9:GXSetIndTexOrder(0,i%3,i%3);break;
        case 10:GXSetIndTexCoordScale(0,i%8,(i>>2)%8);break;
        case 11:GXSetTevIndirect(0,0,0,0,1+i%3,0,0,i&1,0,0);break;
        case 12:gxind_reset();break;
        case 13:gxfx_leave();break;
        case 14:smbita_gx_tev_stage(0,0,1,ci,ai,op,op);break;
        case 15:gxfx_enter();gxfx_set_tev_op_inputs(0,i%4);break;
        }
        /* Any draw flushed by the mutation still uses the previous version. */
        if(draws>before){assert(history[before].serial==old.serial);assert(same_keys(history+before,&old));}
        draw();Draw*r=history+draws-1;
        if(!same_keys(&old,r)){assert(r->serial!=old.serial);++key_changes;}
    }
    assert(key_changes>1000);
    printf("shader structure: 2000 uniform-only changes reuse keys/version; 3000 mixed mutations preserve queued old state; %u changed-key transitions invalidate\n",key_changes);
}
'''
    compile_run(folder,'draw-structure',code)


def early_check(folder):
    code=r'''
#include <assert.h>
#include <stdio.h>
#include <stddef.h>
typedef struct {int current_prim_type,vertex_count,batch_has_texcoord;} GxCore;
static const float*s_dl_ext_verts;static int s_dl_dup_first;
static struct {int mode;}s_gx;
static struct {float mv[16],proj[16];}s_dc;
static int ui,visible=1;static unsigned views,tests;
static int gx_ui_tev_eff(GxCore*gl){return ui;}
static void smbita_build_view_matrices(GxCore*gl){++views;}
int smbita_gxm_early_visible(const void*v,unsigned n,const float*m,const float*p){++tests;return visible;}
'''+EARLY_HELPER+r'''
static void flush(GxCore*gl){
'''
    # Execute the actual new entry block from the adapter, not a parallel copy.
    from adapt_draw_reuse import early
    stub='static void gx_flush_batch_impl(GxCore *gl) {\n    if (gl->vertex_count == 0) return;\n}\n'
    transformed=early(stub)
    body=function(transformed,'gx_flush_batch_impl')
    code+=body[body.index('{')+1:body.rindex('}')]+'}\n'+r'''
int main(void){
    GxCore g={.current_prim_type=0x98,.vertex_count=8,.batch_has_texcoord=1};float v[8]={0};
    s_gx.mode=1;s_dl_ext_verts=v;visible=0;s_dl_dup_first=1;flush(&g);
    assert(!g.vertex_count&&!g.batch_has_texcoord&&!s_dl_dup_first&&g_smbita_early_culled==1);
    visible=1;g.vertex_count=8;assert(smbita_early_geometry_visible(&g));
    unsigned before=tests;
    ui=1;assert(smbita_early_geometry_visible(&g));ui=0;
    s_gx.mode=0;assert(smbita_early_geometry_visible(&g));s_gx.mode=1;
    g.current_prim_type=0xA8;assert(smbita_early_geometry_visible(&g));g.current_prim_type=0xB0;
    assert(smbita_early_geometry_visible(&g));g.current_prim_type=0x98;s_dl_ext_verts=NULL;
    assert(smbita_early_geometry_visible(&g));assert(tests==before);
    puts("early core: rejected geometry clears pending batch state; visible geometry, UI, unconfigured state, lines and uncached vertices keep their original path");
}
'''
    compile_run(folder,'draw-early',code,['-Wno-address'])
    missing=code.replace('int smbita_gxm_early_visible(const void*v,unsigned n,const float*m,const float*p){++tests;return visible;}','')
    missing=missing[:missing.index('int main(void)')]+r'''
int main(void){
    GxCore g={.current_prim_type=0x98,.vertex_count=8,.batch_has_texcoord=1};float vertices[8]={0};
    s_gx.mode=1;s_dl_ext_verts=vertices;
    assert(smbita_early_geometry_visible(&g));assert(!tests&&!views);
    flush(&g);assert(g.vertex_count==8&&g.batch_has_texcoord==1);
    puts("early core: a backend without the optional native bounds API retains normal rendering");
}
'''
    compile_run(folder,'draw-early-no-backend',missing)


def cache_check(folder,upstream):
    types,_=definitions(upstream)
    source=(ROOT/'src/gx_gxm.c').read_text()
    at=source.index('    const int reuse_shader = ',source.index('static void gxm_draw('))
    check=source.index('    if (reuse_shader && gxm.has_last_sh &&',at)
    serial=source[at:check]
    at=check
    predicate=source[at+source[at:].index('(')+1:source.index(') {',at)]
    code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
'''+types+r'''
static GxTevConsts owner;
unsigned g_smbita_shader_structure_serial=77;
const GxTevConsts*const g_smbita_core_tev_constants=&owner;
static int rt_enabled;
static const GxTevConsts *rt_core_tev;
static unsigned rt_shader_serial;
static struct {
    int has_last_sh,last_alpha_elided,last_alpha_strategy;
    unsigned last_shader_serial,last_blend_key;
    const GxTevConsts*last_shader_constants;
    uint8_t last_fog_type,last_dclamp,last_rects,last_liquid;
    int last_mode[4],last_tg[4],last_tg2[4],last_acmp[4];
}gxm;
static int hit(const GxDrawCall*d,int alpha_elided,uint32_t blend_key,uint8_t fog_t,uint8_t dcl,uint8_t has_r){
    int alpha_strategy=0,cheap_liquid=0;
    const GxDrawConsts*c=d->dc;const GxTevConsts*t=d->tc;
'''+serial+'\nreturn '+predicate+';\n}\n'+r'''
int main(void){
    GxDrawConsts c={0};GxDrawCall d={.dc=&c,.tc=&owner,.tc_serial=1};
    gxm.has_last_sh=1;gxm.last_shader_serial=77;gxm.last_shader_constants=&owner;
    for(unsigned i=0;i<2000;++i){++d.tc_serial;owner.mat[0]=(float)i;assert(hit(&d,0,0,0,0,0));}
    ++g_smbita_shader_structure_serial;assert(!hit(&d,0,0,0,0,0));--g_smbita_shader_structure_serial;
    assert(!hit(&d,1,0,0,0,0));assert(!hit(&d,0,1,0,0,0));
    assert(!hit(&d,0,0,1,0,0));assert(!hit(&d,0,0,0,1,0));assert(!hit(&d,0,0,0,0,1));
    for(unsigned i=0;i<4;++i){c.mode[i]=1;assert(!hit(&d,0,0,0,0,0));c.mode[i]=0;}
    for(unsigned i=0;i<4;++i){c.tg[i]=1;assert(!hit(&d,0,0,0,0,0));c.tg[i]=0;}
    for(unsigned i=0;i<3;++i){c.tg2[i]=1;assert(!hit(&d,0,0,0,0,0));c.tg2[i]=0;
        c.acmp[i]=1;assert(!hit(&d,0,0,0,0,0));c.acmp[i]=0;}
    GxTevConsts foreign=owner;d.tc=&foreign;assert(!hit(&d,0,0,0,0,0));
    gxm.last_shader_constants=&foreign;gxm.last_shader_serial=d.tc_serial;
    assert(hit(&d,0,0,0,0,0));++d.tc_serial;assert(!hit(&d,0,0,0,0,0));
    rt_enabled=1;rt_core_tev=&owner;d.tc=&owner;rt_shader_serial=89;
    gxm.last_shader_constants=NULL;gxm.last_shader_serial=89;
    assert(hit(&d,0,0,0,0,0));++rt_shader_serial;assert(!hit(&d,0,0,0,0,0));
    --rt_shader_serial;d.tc=&foreign;assert(!hit(&d,0,0,0,0,0));
    puts("native shader shortcut: uniform changes reuse; structure/alpha/blend/fog/texgen/UI/geometry changes invalidate; foreign constant streams retain their original serial contract");
}
'''
    compile_run(folder,'draw-cache',code,['-Wno-address'])


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('upstream',type=Path);p.add_argument('output',type=Path)
    args=p.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    structure_check(args.output,args.upstream);early_check(args.output);cache_check(args.output,args.upstream)
