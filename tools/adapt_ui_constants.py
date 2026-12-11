"""Prepare only shader-observable constants for the simple UI pipeline."""
from adapt_gx_state_guards import function_span

CORE=r'''
unsigned g_smbita_ui_fast_builds;
#if defined(__vita__) || defined(SMBITA_HOST_TEST_UI_EYE)
#ifndef SMBITA_HOST_TEST_UI_EYE
extern int smbita_ui_eye_space_enabled __attribute__((weak));
#endif
static int smbita_ui_quad_eye_space(const GxCore *gl) {
    /* Explicit UVs are independent of the positions we transform. Scoped
     * orthographic UI avoids changing 3D, perspective and generated UVs. */
#ifndef SMBITA_HOST_TEST_UI_EYE
    if (!&smbita_ui_eye_space_enabled || !smbita_ui_eye_space_enabled) return 0;
#endif
    return gl->projection_type == 1 && gl->ui_tev && gl->bound_textures[0] &&
           s_tg_src[0] == 4 && g_mtx_trace <= 0 && g_glyph_trace <= 0;
}

static void smbita_ui_transform_quad(const GxCore *gl, float *v) {
    int index = gl->current_mtx_idx;
    if (index < 0 || index >= 32) index = 0;
    const float (*m)[4] = gl->modelview_matrices[index];
    for (unsigned i = 0; i < 4; ++i, v += 16) {
        float x = v[0], y = v[1], z = v[2];
        for (unsigned r = 0; r < 3; ++r)
            v[r] = m[r][0] * x + m[r][1] * y + m[r][2] * z + m[r][3];
    }
}
#endif

static int smbita_same_texture_binding(GxCore *gl,int stage,GXTexObj *obj) {
    if(g_glyph_trace>0 || g_mtx_trace>0) return 0;
    if(gl->vertex_count && !s_smbita_ui_quad_batch) return 0;
    if(!obj) {
        if(gl->bound_textures[stage]) return 0;
        s_bound_obj[stage]=NULL;return 1;
    }
    unsigned id=obj->tex_id;
    /* Only tex_resolve's side-effect-free valid-generation path. Stale
     * objects and EFB-copy handles retain the original flush/resolve path. */
    if(!id || id>=TC_ID_BASE || id>(unsigned)s_ntr) return 0;
    TexRec *r=&s_tr[id-1];
    if(r->gen!=obj->tex_gen || !r->handle || r->handle!=gl->bound_textures[stage]) return 0;
    r->last_used=s_tex_frame;s_bound_obj[stage]=obj;return 1;
}
static int smbita_ui_simple_draw(GxCore *gl) {
    return (!s_gx.mode || s_ui_eff) && g_mtx_trace<=0 && g_glyph_trace<=0;
}
static void smbita_ui_build_constants(GxCore *gl) {
    ++g_smbita_ui_fast_builds;
    smbita_build_view_matrices(gl);
    if (s_smbita_ui_quad_batch == 2) {
        static const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        memcpy(s_dc.mv, identity, sizeof identity);
        s_smbita_matrices.valid &= ~2u;
    }
    s_dc.mode[0]=0;
    s_dc.acmp[0]=gl->current_alpha_compare ? gl->current_alpha_comp0 : 7;
    s_dc.acmp[1]=gl->current_alpha_compare ? gl->current_alpha_comp1 : 7;
    s_dc.acmp[2]=gl->current_alpha_op;
    s_dc.acmp[3]=gl->current_alpha_ref0 | (gl->current_alpha_ref1<<8);
    int pos=0,nrm=0,norm=0,post=0,q1=0,valid=0,src=0;
    for(unsigned i=0;i<8;++i) {
        if(gl->bound_textures[i]) valid|=1<<i;
        if(s_tg_src[i]==0) pos|=1<<i;
        if(s_tg_src[i]==1) {
            nrm|=1<<i;if(s_tg_norm[i])norm|=1<<i;
            if(tex_ptmtx_index(s_tg_post[i])>=0)post|=1<<i;
        }
        if(s_tg_func[i]==1)q1|=1<<i;
        if(s_multi_tc && (s_tg_src[i]==5 || s_tg_src[i]==6))src|=(s_tg_src[i]-4)<<(2*i);
    }
    s_dc.tg[0]=pos;s_dc.tg[1]=src;s_dc.tg[2]=nrm;s_dc.tg[3]=norm;
    s_dc.tg2[0]=post;s_dc.tg2[1]=valid;s_dc.tg2[2]=q1;
    if(gl->batch_has_texcoord && gl->bound_textures[0]) {
        static const Mtx identity={{1,0,0,0},{0,1,0,0},{0,0,1,0}};
        static const float gl_identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
        unsigned bit=4u;int id=gl->current_tex_coord_gen[0];
        if(id>=30 && id<60) {
            smbita_mtx34_cached(gl->texture_matrices[(id-30)/3],s_dc.texmtx[0],s_smbita_matrices.texture[0],bit);
            s_smbita_matrices.identity&=~bit;
        } else if(!(s_smbita_matrices.valid&bit) || !(s_smbita_matrices.identity&bit)) {
            memcpy(s_dc.texmtx[0],gl_identity,sizeof gl_identity);
            memcpy(s_smbita_matrices.texture[0],identity,sizeof identity);
            s_smbita_matrices.valid|=bit;s_smbita_matrices.identity|=bit;
        }
    }
    if(s_fog_on && !s_fog_shape_off && s_fog_type && !(s_fog_type&8) && gl->projection_type==0) {
        s_dc.fog[0]=(float)s_fog_type;s_dc.fog[1]=s_fog_start;s_dc.fog[2]=s_fog_end;s_dc.fog[3]=0;
    } else memset(s_dc.fog,0,sizeof s_dc.fog);
    memcpy(s_dc.fog_color,s_fog_color,sizeof s_dc.fog_color);
    /* Leave dirty TEV/light/post state pending for the next actual 3D draw.
     * Neither the simple vertex nor fragment shader consumes those fields. */
}
'''

def adapt(source):
    decl='} GxCore;'
    if source.count(decl)!=1:raise ValueError('Review UI core type boundary')
    source=source.replace(decl,decl+'\nstatic int smbita_ui_simple_draw(GxCore *);\nstatic void smbita_ui_build_constants(GxCore *);\nstatic int smbita_same_texture_binding(GxCore *,int,GXTexObj *);',1)
    source=source.replace(decl,decl+'''
#if defined(__vita__) || defined(SMBITA_HOST_TEST_UI_EYE)
static int smbita_ui_quad_eye_space(const GxCore *);
static void smbita_ui_transform_quad(const GxCore *, float *);
#endif
''',1)
    old='''    gx_build_matrices(gl);
    s_ui_eff = gx_ui_tev_eff(gl);
    gxfx_build(gl);
    tex_ext_build(gl); /* texgen-src / fog constants */'''
    new='''    s_ui_eff = gx_ui_tev_eff(gl);
    if(smbita_ui_simple_draw(gl)) smbita_ui_build_constants(gl);
    else {
        gx_build_matrices(gl);
        gxfx_build(gl);
        tex_ext_build(gl); /* texgen-src / fog constants */
    }'''
    if source.count(old)!=1:raise ValueError('Review UI constant dispatch')
    source=source.replace(old,new,1)
    # Exact equality at the state owner retains existing compatible quad
    # batching; changed matrices still flush before mutation.
    for name,field,limit in (('core_load_modelview_matrix','modelview_matrices',32),('core_load_texture_matrix','texture_matrices',16)):
        a,_,b=function_span(source,name);body=source[a:b]
        marker='    gx_flush_pending(gl);'
        if body.count(marker)!=1:raise ValueError('Review matrix state owner '+name)
        body=body.replace(marker,f'    if(g_mtx_trace<=0 && (!gl->vertex_count || s_smbita_ui_quad_batch) && !memcmp(gl->{field}[index],mtx,sizeof(Mtx))) return;\n'+marker,1)
        if name == 'core_load_modelview_matrix':
            body=body.replace(marker, '''    if (s_smbita_ui_quad_batch == 2 && gl->vertex_count) {
        memcpy(gl->modelview_matrices[index], mtx, sizeof(Mtx));
        return;
    }
'''+marker,1)
        source=source[:a]+body+source[b:]
    guards={
        'core_set_blend_mode':'gl->current_blend_mode==type && gl->current_blend_src==src && gl->current_blend_dst==dst && gl->current_blend_op==op',
        'core_set_z_mode':'gl->current_z_compare==compare_enable && gl->current_z_func==func && gl->current_z_update==update_enable',
        'core_set_cull_mode':'gl->current_cull_mode==mode',
    }
    for name,condition in guards.items():
        a,_,b=function_span(source,name);body=source[a:b]
        marker='    gx_flush_pending(gl);'
        if body.count(marker)!=1:raise ValueError('Review scalar state owner '+name)
        body=body.replace(marker,f'    if((!gl->vertex_count || s_smbita_ui_quad_batch) && ({condition})) return;\n'+marker,1)
        source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'core_bind_texture');body=source[a:b]
    marker='    gx_flush_pending(gl);'
    if body.count(marker)!=1:raise ValueError('Review texture binding owner')
    body=body.replace(marker,'    if(smbita_same_texture_binding(gl,stage,tex)) return;\n'+marker,1)
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'gx_flush_batch');body=source[a:b]
    body=body[:-1]+'    s_smbita_ui_quad_batch=0;\n'+body[-1:]
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'GXBegin');body=source[a:b]
    marker='    if (g_core)'
    if body.count(marker)!=1:raise ValueError('Review raw GXBegin boundary')
    body=body.replace(marker,'    if(s_smbita_ui_quad_batch) {gx_flush_pending(g_core);s_smbita_ui_quad_batch=0;}\n'+marker,1)
    source=source[:a]+body+source[b:]
    return 'static unsigned s_smbita_ui_quad_batch;\n'+source+CORE
