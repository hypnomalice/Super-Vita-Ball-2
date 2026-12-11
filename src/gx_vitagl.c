/* Native implementation of upstream gx_gpu.h. No SDL/window/HFR backend. */
#include "gx_gpu.h"
#include "gx_program.h"
#include "gx_vitagl.h"
#include "vita_config.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif

typedef struct Texture {GLuint id;int w,h,mips;size_t bytes;unsigned last_copy_frame;struct Texture *next;} Texture;
typedef struct FastLocs {
    GLint proj,mv,nrm,texmtx0,post0,mode,ui,has_tex,tex_valid,depth_clamp_loc;
    GLint tg[6],fog,fog_color,acmp,c0,c1;
    GLint chan,chanfn,mat,amb,lpos,ldir,lcos,ldist,lcol;
    GLint cin0,ain0,cop0,aop0,ord0,konst0,reg;
} FastLocs;
typedef struct Fast2Locs {
    GLint proj,mv,nrm,texmtx0,texmtx1,texmtx2,post0,post1,post2,tex_valid,tev_n,depth_clamp_loc;
    GLint tg[6],fog,fog_color,acmp,acmp_ref;
    GLint chan,chanfn,mat,amb,lpos,ldir,lcos,ldist,lcol;
    GLint cin0,ain0,cop0,aop0,ord0,konst0;
    GLint cin1,ain1,cop1,aop1,ord1,konst1;
    GLint cin2,ain2,cop2,aop2,ord2,konst2,reg;
} Fast2Locs;
typedef struct UltraLocs {
    GLint proj,mv,nrm,texmtx0,post0,mode,depth_clamp_loc;
    GLint tg[6],fog,fog_color,c0,c1,post_mul,alpha_ref,u_mode;
    GLint chan,chanfn,mat,amb,lpos,ldir,lcos,ldist,lcol;
} UltraLocs;
typedef struct PendingBatch {
    int active;
    int prim,tier,depth_clamp,no_cull,has_rects,u_mode; /* tier: 0=uber, 1=fast1, 2=fast2, 3=ultra */
    float alpha_ref;
    float post_mul[4];
    unsigned base_vert,count;
    unsigned tc_serial;
    GxDrawConsts dc;
    GxTevConsts tc;
    float last_vert[GXV_FLOATS];
} PendingBatch;
static struct {
    FILE *report;GLuint program,fast_program,fast2_program,ultra_program,active_program,vbo,rectbo,ebo,copy_fbo;int ready;
    uint64_t copy_ticket;size_t copy_sizes[8];
    Texture *textures,*bound[8],*capture;
    unsigned active_unit;
    unsigned errors,draws;uint64_t bytes;
    unsigned char *frame,*rgba;size_t frame_capacity,rgba_capacity;
    GLint proj,mv,nrm,texmtx,post,mode,ui,has_tex,uvclamp,scale,tex_valid,depth_clamp_loc;
    GLint tg[6],fog,fog_color,acmp,c0,c1;
    GLint chan,chanfn,mat,amb,lpos,ldir,lcos,ldist,lcol;
    GLint cin,ain,cop,aop,ord,konst,reg,tev_n,ind_on,ind_n,iord,imtx,tind;
    GLint sizes[8];
    FastLocs fast;
    Fast2Locs fast2;
    UltraLocs ultra;
    /* Uniform caches per program (avoid redundant glUniform* calls). */
    GxDrawConsts last_dc,last_fast_dc,last_fast2_dc,last_ultra_dc;
    int has_last_dc,has_last_fast_dc,has_last_fast_3d,has_last_fast2_dc,has_last_ultra_dc,has_last_ultra_3d;
    int last_dc_depth_clamp,last_fast_depth_clamp,last_fast2_depth_clamp,last_ultra_depth_clamp,last_ultra_u_mode;
    float last_ultra_alpha_ref,last_ultra_post_mul[4];
    unsigned last_tc_serial,last_fast_tc_serial,last_fast2_tc_serial,last_ultra_tc_serial;
    int has_last_tc,has_last_fast_tc,has_last_fast2_tc,has_last_ultra_tc;
    int cull_on,attr7_on;
    /* Double-buffered per-frame vertex ring (163840 verts/slot, U32 quad EBO,
     * mapped once per frame, constant glVertexAttribPointer offsets). */
    unsigned ring_slot,ring_vert_pos;
    float *vbo_slot_ptr,*rect_slot_ptr;
    PendingBatch batch;
    /* Lightweight per-frame hardware profiler (never inside draw except timer accum). */
    uint64_t prof_last_us,prof_swap_us,prof_draw_us,prof_flush_us,prof_copy_us;
    uint64_t prof_tk_us,prof_po_us,prof_ui_us;
    unsigned prof_frames,prof_draws,prof_gdraws,prof_fast_draws,prof_fast2_draws,prof_ultra_draws,prof_uber_draws,prof_tc_uploads,prof_tex_creates,prof_reads;
    unsigned prof_ui,prof_t1,prof_t2,prof_t3p,prof_ind,prof_wraps,prof_max_fverts,cur_fverts;
    unsigned batch_tc_serial;int has_batch_tc;
    char ulog[24][180];unsigned ulog_n;
} gpu;
uint64_t g_smbita_prof_gxc_us=0,g_smbita_prof_dl_us=0,g_smbita_prof_au_us=0,g_smbita_prof_tev_us=0;
int g_smbita_prof_sample=0;
extern uint32_t g_some_perf_timer10,g_some_perf_timer12,g_some_perf_timer14;
#define TEXTURE_BUDGET (96u*1024u*1024u)
#define RING_SLOTS 3u
#define RING_VERTS_PER_SLOT 131072u
void smbita_gx_set_report(FILE *report){gpu.report=report;}
unsigned smbita_gx_errors(void){return gpu.errors;}
uint64_t smbita_gx_texture_bytes(void){return gpu.bytes;}
unsigned smbita_gx_draw_count(void){return gpu.draws;}
static void failure(const char *where){++gpu.errors;fprintf(gpu.report?gpu.report:stderr,"GX Vita backend error: %s\n",where);}
static int check_gl(const char *where){GLenum e=glGetError();if(!e)return 1;failure(where);fprintf(gpu.report?gpu.report:stderr,"GL error=%u\n",(unsigned)e);return 0;}
static GLint location(const char *name){return glGetUniformLocation(gpu.program,name);}
static void flush_batch(void);
static void map_ring_slot(void){
    if(gpu.vbo_slot_ptr)return;
    const size_t voff=(size_t)gpu.ring_slot*RING_VERTS_PER_SLOT*GXV_FLOATS*sizeof(float);
    const size_t vlen=(size_t)RING_VERTS_PER_SLOT*GXV_FLOATS*sizeof(float);
    glBindBuffer(GL_ARRAY_BUFFER,gpu.vbo);
    gpu.vbo_slot_ptr=(float *)glMapBufferRange(GL_ARRAY_BUFFER,(GLintptr)voff,(GLsizeiptr)vlen,GL_MAP_WRITE_BIT|GL_MAP_UNSYNCHRONIZED_BIT);
    const size_t roff=(size_t)gpu.ring_slot*RING_VERTS_PER_SLOT*4u*sizeof(float);
    const size_t rlen=(size_t)RING_VERTS_PER_SLOT*4u*sizeof(float);
    glBindBuffer(GL_ARRAY_BUFFER,gpu.rectbo);
    gpu.rect_slot_ptr=(float *)glMapBufferRange(GL_ARRAY_BUFFER,(GLintptr)roff,(GLsizeiptr)rlen,GL_MAP_WRITE_BIT|GL_MAP_UNSYNCHRONIZED_BIT);
}
static void unmap_ring_slot(void){
    if(gpu.vbo_slot_ptr){glBindBuffer(GL_ARRAY_BUFFER,gpu.vbo);glUnmapBuffer(GL_ARRAY_BUFFER);gpu.vbo_slot_ptr=NULL;}
    if(gpu.rect_slot_ptr){glBindBuffer(GL_ARRAY_BUFFER,gpu.rectbo);glUnmapBuffer(GL_ARRAY_BUFFER);gpu.rect_slot_ptr=NULL;}
}
static int single_ge_thresh(int cmp,int ref,float *out_t){
    if(cmp==7 || (cmp==3 && ref==255) || (cmp==6 && ref==0)){*out_t=-1.0f;return 1;}
    if(cmp==0 || (cmp==1 && ref==0)){*out_t=2.0f;return 1;}
    if(cmp==4){*out_t=((float)ref+0.5f)/255.0f;return 1;}
    if(cmp==6){*out_t=((float)ref-0.5f)/255.0f;return 1;}
    if(cmp==5 && ref==0){*out_t=0.5f/255.0f;return 1;}
    return 0;
}
static int simple_alpha_ref(const int acmp[4],float *out_ref){
    const int c0=acmp[0],c1=acmp[1],op=acmp[2];
    const int r0=acmp[3]&255,r1=(acmp[3]>>8)&255;
    float t0,t1;
    if((op==0 || op==1) && single_ge_thresh(c0,r0,&t0) && single_ge_thresh(c1,r1,&t1)){
        *out_ref=(op==0)?((t0>t1)?t0:t1):((t0<t1)?t0:t1);
        return 1;
    }
    return 0;
}
static int select_tier(const GxDrawCall *d,int *out_umode,float *out_aref,float out_pmul[4]){
    const GxDrawConsts *c=d->dc;const GxTevConsts *t=d->tc;
    *out_umode=0;*out_aref=-1.0f;
    out_pmul[0]=1.0f;out_pmul[1]=1.0f;out_pmul[2]=1.0f;out_pmul[3]=1.0f;
    if(gpu.ultra_program){
        if(c->mode[0]==0 || c->mode[1]!=0){
            if(c->mode[1]==0){*out_umode=c->mode[2]?1:0;*out_aref=-1.0f;return 3;}
            if(simple_alpha_ref(c->acmp,out_aref)){*out_umode=c->mode[2]?3:0;return 3;}
        } else {
            int ok_stages=(t->misc[0]==1);
            if(!ok_stages && t->misc[0]==2 && t->misc[1]==0 && t->ord[1][1]<0 && t->ord[1][3]==0 &&
               t->cop[1][0]==0 && t->cop[1][1]==0 && t->cop[1][2]==0 &&
               t->aop[1][0]==0 && t->aop[1][1]==0 && t->aop[1][2]==0 &&
               t->cin[1][0]==15 && t->cin[1][3]==15 && ((t->cin[1][1]==0 && t->cin[1][2]==14) || (t->cin[1][1]==14 && t->cin[1][2]==0)) &&
               t->ain[1][0]==7 && t->ain[1][3]==7 && ((t->ain[1][1]==0 && t->ain[1][2]==6) || (t->ain[1][1]==6 && t->ain[1][2]==0)) &&
               (t->cop[0][3]>>1)==0 && (t->aop[0][3]>>1)==0){
                ok_stages=1;
                memcpy(out_pmul,t->konst[1],4*sizeof(float));
            }
            if(ok_stages && t->misc[1]==0 && t->ord[0][0]<=0 && t->ord[0][1]<=1 && t->ord[0][2]!=0 && t->ord[0][3]==0 &&
               t->cop[0][0]==0 && t->cop[0][1]==0 && t->cop[0][2]==0 &&
               t->aop[0][0]==0 && t->aop[0][1]==0 && t->aop[0][2]==0 &&
               simple_alpha_ref(c->acmp,out_aref)){
                const int *ci=t->cin[0],*ai=t->ain[0];
                const int tm=t->ord[0][1];
                const int tex_ok=(tm==0 && (c->tg2[1]&1)!=0) || (tm==1 && (c->tg2[1]&2)!=0);
                const int mod_rgb=(ci[0]==15 && ci[3]==15 && ((ci[1]==8 && ci[2]==10) || (ci[1]==10 && ci[2]==8)));
                const int mod_a=(ai[0]==7 && ai[3]==7 && ((ai[1]==4 && ai[2]==5) || (ai[1]==5 && ai[2]==4)));
                const int ras_a=(ai[0]==7 && ai[1]==7 && ai[2]==7 && ai[3]==5);
                if(tex_ok && mod_rgb && mod_a){*out_umode=(tm==1)?5:1;return 3;}
                if(tex_ok && mod_rgb && ras_a){*out_umode=(tm==1)?6:4;return 3;}
                if(ci[0]==15 && ci[1]==15 && ci[2]==15 && ci[3]==10 && ras_a){*out_umode=0;return 3;}
                if(tex_ok && ci[0]==15 && ci[1]==15 && ci[2]==15 && ci[3]==8 && ai[0]==7 && ai[1]==7 && ai[2]==7 && ai[3]==4){*out_umode=(tm==1)?7:2;return 3;}
            }
        }
    }
    if(gpu.fast_program){
        if(c->mode[0]==0 || c->mode[1]!=0)return 1;
        if(t->misc[0]==1 && t->ord[0][0]<=0 && (t->ord[0][1]<=1 || t->ord[0][1]==7))return 1;
    }
    if(gpu.fast2_program && c->mode[0]!=0 && c->mode[1]==0){
        if((t->misc[0]==2 || t->misc[0]==3) &&
           t->ord[0][0]<=2 && t->ord[0][1]<=3 &&
           t->ord[1][0]<=2 && t->ord[1][1]<=3 &&
           (t->misc[0]==2 || (t->ord[2][0]<=2 && t->ord[2][1]<=3)))return 2;
    }
    return 0;
}
static void upload_ultra(const GxDrawConsts *c,const GxTevConsts *t,unsigned tc_serial,int depth_clamp,int u_mode,float alpha_ref,const float post_mul[4]){
    if(gpu.active_program!=gpu.ultra_program){glUseProgram(gpu.ultra_program);gpu.active_program=gpu.ultra_program;}
    const int force=!gpu.has_last_ultra_dc;
    const GxDrawConsts *p=&gpu.last_ultra_dc;
    if(force || memcmp(p->proj,c->proj,sizeof c->proj)!=0)glUniformMatrix4fv(gpu.ultra.proj,1,GL_FALSE,c->proj);
    if(force || memcmp(p->mv,c->mv,sizeof c->mv)!=0)glUniformMatrix4fv(gpu.ultra.mv,1,GL_FALSE,c->mv);
    if(force || memcmp(p->texmtx[0],c->texmtx[0],sizeof c->texmtx[0])!=0)glUniformMatrix4fv(gpu.ultra.texmtx0,1,GL_FALSE,&c->texmtx[0][0]);
    if(force || p->mode[0]!=c->mode[0])glUniform1i(gpu.ultra.mode,c->mode[0]);
    if(force || gpu.last_ultra_depth_clamp!=depth_clamp){glUniform1i(gpu.ultra.depth_clamp_loc,depth_clamp?1:0);gpu.last_ultra_depth_clamp=depth_clamp;}
    if(force || gpu.last_ultra_u_mode!=u_mode){glUniform1i(gpu.ultra.u_mode,u_mode);gpu.last_ultra_u_mode=u_mode;}
    if(force || gpu.last_ultra_alpha_ref!=alpha_ref){glUniform1f(gpu.ultra.alpha_ref,alpha_ref);gpu.last_ultra_alpha_ref=alpha_ref;}
    if(force || memcmp(gpu.last_ultra_post_mul,post_mul,4*sizeof(float))!=0){glUniform4fv(gpu.ultra.post_mul,1,post_mul);memcpy(gpu.last_ultra_post_mul,post_mul,4*sizeof(float));}
    if(force || p->tg[0]!=c->tg[0])glUniform1i(gpu.ultra.tg[0],c->tg[0]);
    if(force || p->tg[2]!=c->tg[2])glUniform1i(gpu.ultra.tg[2],c->tg[2]);
    if(u_mode==3){
        if(force || memcmp(p->tev_c0,c->tev_c0,sizeof c->tev_c0)!=0)glUniform4fv(gpu.ultra.c0,1,c->tev_c0);
        if(force || memcmp(p->tev_c1,c->tev_c1,sizeof c->tev_c1)!=0)glUniform4fv(gpu.ultra.c1,1,c->tev_c1);
    }
    if(c->mode[0]!=0){
        const int f3d=!gpu.has_last_ultra_3d;
        if(f3d || memcmp(p->nrm,c->nrm,sizeof c->nrm)!=0)glUniformMatrix4fv(gpu.ultra.nrm,1,GL_FALSE,c->nrm);
        if(f3d || p->tg[1]!=c->tg[1])glUniform1i(gpu.ultra.tg[1],c->tg[1]);
        if(f3d || p->tg[3]!=c->tg[3])glUniform1i(gpu.ultra.tg[3],c->tg[3]);
        if(f3d || p->tg2[0]!=c->tg2[0])glUniform1i(gpu.ultra.tg[4],c->tg2[0]);
        if(f3d || p->tg2[2]!=c->tg2[2])glUniform1i(gpu.ultra.tg[5],c->tg2[2]);
        if(f3d || memcmp(p->fog,c->fog,sizeof c->fog)!=0)glUniform4fv(gpu.ultra.fog,1,c->fog);
        if(f3d || memcmp(p->fog_color,c->fog_color,sizeof c->fog_color)!=0)glUniform4fv(gpu.ultra.fog_color,1,c->fog_color);
        gpu.has_last_ultra_3d=1;
        if(!gpu.has_last_ultra_tc || gpu.last_ultra_tc_serial!=tc_serial){
            gpu.last_ultra_tc_serial=tc_serial;gpu.has_last_ultra_tc=1;++gpu.prof_tc_uploads;
            if(c->tg2[0]&1)glUniformMatrix4fv(gpu.ultra.post0,1,GL_FALSE,&t->tg_post[0][0]);
            glUniform4iv(gpu.ultra.chan,2,&t->chan[0][0]);
            glUniform4fv(gpu.ultra.mat,1,t->mat);
            if(t->chan[0][0]!=0 || t->chan[1][0]!=0){
                glUniform4iv(gpu.ultra.chanfn,2,&t->chanfn[0][0]);
                glUniform4fv(gpu.ultra.amb,1,t->amb);
                if(t->chan[0][3]!=0 || t->chan[1][3]!=0){
                    glUniform4fv(gpu.ultra.lpos,8,&t->lpos[0][0]);glUniform4fv(gpu.ultra.ldir,8,&t->ldir[0][0]);
                    glUniform4fv(gpu.ultra.lcos,8,&t->lcos[0][0]);glUniform4fv(gpu.ultra.ldist,8,&t->ldist[0][0]);glUniform4fv(gpu.ultra.lcol,8,&t->lcol[0][0]);
                }
            }
        }
    }
    gpu.last_ultra_dc=*c;gpu.has_last_ultra_dc=1;
}
static void upload_fast(const GxDrawConsts *c,const GxTevConsts *t,unsigned tc_serial,int depth_clamp){
    if(gpu.active_program!=gpu.fast_program){glUseProgram(gpu.fast_program);gpu.active_program=gpu.fast_program;}
    const int force=!gpu.has_last_fast_dc;
    const GxDrawConsts *p=&gpu.last_fast_dc;
    if(force || memcmp(p->proj,c->proj,sizeof c->proj)!=0)glUniformMatrix4fv(gpu.fast.proj,1,GL_FALSE,c->proj);
    if(force || memcmp(p->mv,c->mv,sizeof c->mv)!=0)glUniformMatrix4fv(gpu.fast.mv,1,GL_FALSE,c->mv);
    if(force || memcmp(p->texmtx[0],c->texmtx[0],sizeof c->texmtx[0])!=0)glUniformMatrix4fv(gpu.fast.texmtx0,1,GL_FALSE,&c->texmtx[0][0]);
    if(force || p->mode[0]!=c->mode[0])glUniform1i(gpu.fast.mode,c->mode[0]);
    if(force || p->mode[1]!=c->mode[1])glUniform1i(gpu.fast.ui,c->mode[1]);
    if(force || p->mode[2]!=c->mode[2])glUniform1i(gpu.fast.has_tex,c->mode[2]);
    if(force || gpu.last_fast_depth_clamp!=depth_clamp){glUniform1i(gpu.fast.depth_clamp_loc,depth_clamp?1:0);gpu.last_fast_depth_clamp=depth_clamp;}
    if(force || p->tg[0]!=c->tg[0])glUniform1i(gpu.fast.tg[0],c->tg[0]);
    if(force || p->tg[1]!=c->tg[1])glUniform1i(gpu.fast.tg[1],c->tg[1]);
    if(force || p->tg[2]!=c->tg[2])glUniform1i(gpu.fast.tg[2],c->tg[2]);
    if(force || p->tg[3]!=c->tg[3])glUniform1i(gpu.fast.tg[3],c->tg[3]);
    if(force || p->tg2[0]!=c->tg2[0])glUniform1i(gpu.fast.tg[4],c->tg2[0]);
    if(force || p->tg2[2]!=c->tg2[2])glUniform1i(gpu.fast.tg[5],c->tg2[2]);
    if(force || memcmp(p->acmp,c->acmp,sizeof c->acmp)!=0)glUniform4iv(gpu.fast.acmp,1,c->acmp);
    if(force || memcmp(p->tev_c0,c->tev_c0,sizeof c->tev_c0)!=0)glUniform4fv(gpu.fast.c0,1,c->tev_c0);
    if(force || memcmp(p->tev_c1,c->tev_c1,sizeof c->tev_c1)!=0)glUniform4fv(gpu.fast.c1,1,c->tev_c1);
    if(force || memcmp(p->fog,c->fog,sizeof c->fog)!=0)glUniform4fv(gpu.fast.fog,1,c->fog);
    if(force || memcmp(p->fog_color,c->fog_color,sizeof c->fog_color)!=0)glUniform4fv(gpu.fast.fog_color,1,c->fog_color);
    if(c->mode[0]!=0 && c->mode[1]==0){
        const int f3d=!gpu.has_last_fast_3d;
        if(f3d || memcmp(p->nrm,c->nrm,sizeof c->nrm)!=0)glUniformMatrix4fv(gpu.fast.nrm,1,GL_FALSE,c->nrm);
        if(f3d || p->tg2[1]!=c->tg2[1])glUniform1i(gpu.fast.tex_valid,c->tg2[1]);
        gpu.has_last_fast_3d=1;
        if(!gpu.has_last_fast_tc || gpu.last_fast_tc_serial!=tc_serial){
            gpu.last_fast_tc_serial=tc_serial;gpu.has_last_fast_tc=1;++gpu.prof_tc_uploads;
            glUniformMatrix4fv(gpu.fast.post0,1,GL_FALSE,&t->tg_post[0][0]);
            glUniform4iv(gpu.fast.chan,2,&t->chan[0][0]);glUniform4iv(gpu.fast.chanfn,2,&t->chanfn[0][0]);
            glUniform4fv(gpu.fast.mat,1,t->mat);glUniform4fv(gpu.fast.amb,1,t->amb);
            glUniform4fv(gpu.fast.lpos,8,&t->lpos[0][0]);glUniform4fv(gpu.fast.ldir,8,&t->ldir[0][0]);
            glUniform4fv(gpu.fast.lcos,8,&t->lcos[0][0]);glUniform4fv(gpu.fast.ldist,8,&t->ldist[0][0]);glUniform4fv(gpu.fast.lcol,8,&t->lcol[0][0]);
            glUniform4iv(gpu.fast.cin0,1,&t->cin[0][0]);glUniform4iv(gpu.fast.ain0,1,&t->ain[0][0]);
            glUniform4iv(gpu.fast.cop0,1,&t->cop[0][0]);glUniform4iv(gpu.fast.aop0,1,&t->aop[0][0]);glUniform4iv(gpu.fast.ord0,1,&t->ord[0][0]);
            glUniform4fv(gpu.fast.konst0,1,&t->konst[0][0]);glUniform4fv(gpu.fast.reg,4,&t->reg[0][0]);
        }
    }
    gpu.last_fast_dc=*c;gpu.has_last_fast_dc=1;
}
static void upload_fast2(const GxDrawConsts *c,const GxTevConsts *t,unsigned tc_serial,int depth_clamp){
    if(gpu.active_program!=gpu.fast2_program){glUseProgram(gpu.fast2_program);gpu.active_program=gpu.fast2_program;}
    const int force=!gpu.has_last_fast2_dc;
    const GxDrawConsts *p=&gpu.last_fast2_dc;
    if(force || memcmp(p->proj,c->proj,sizeof c->proj)!=0)glUniformMatrix4fv(gpu.fast2.proj,1,GL_FALSE,c->proj);
    if(force || memcmp(p->mv,c->mv,sizeof c->mv)!=0)glUniformMatrix4fv(gpu.fast2.mv,1,GL_FALSE,c->mv);
    if(force || memcmp(p->nrm,c->nrm,sizeof c->nrm)!=0)glUniformMatrix4fv(gpu.fast2.nrm,1,GL_FALSE,c->nrm);
    if(force || memcmp(p->texmtx[0],c->texmtx[0],sizeof c->texmtx[0])!=0)glUniformMatrix4fv(gpu.fast2.texmtx0,1,GL_FALSE,&c->texmtx[0][0]);
    if(force || memcmp(p->texmtx[1],c->texmtx[1],sizeof c->texmtx[1])!=0)glUniformMatrix4fv(gpu.fast2.texmtx1,1,GL_FALSE,&c->texmtx[1][0]);
    if(force || memcmp(p->texmtx[2],c->texmtx[2],sizeof c->texmtx[2])!=0)glUniformMatrix4fv(gpu.fast2.texmtx2,1,GL_FALSE,&c->texmtx[2][0]);
    if(force || p->tg2[1]!=c->tg2[1])glUniform1i(gpu.fast2.tex_valid,c->tg2[1]);
    if(force || gpu.last_fast2_depth_clamp!=depth_clamp){glUniform1i(gpu.fast2.depth_clamp_loc,depth_clamp?1:0);gpu.last_fast2_depth_clamp=depth_clamp;}
    if(force || p->tg[0]!=c->tg[0])glUniform1i(gpu.fast2.tg[0],c->tg[0]);
    if(force || p->tg[1]!=c->tg[1])glUniform1i(gpu.fast2.tg[1],c->tg[1]);
    if(force || p->tg[2]!=c->tg[2])glUniform1i(gpu.fast2.tg[2],c->tg[2]);
    if(force || p->tg[3]!=c->tg[3])glUniform1i(gpu.fast2.tg[3],c->tg[3]);
    if(force || p->tg2[0]!=c->tg2[0])glUniform1i(gpu.fast2.tg[4],c->tg2[0]);
    if(force || p->tg2[2]!=c->tg2[2])glUniform1i(gpu.fast2.tg[5],c->tg2[2]);
    if(force || memcmp(p->acmp,c->acmp,sizeof c->acmp)!=0){
        glUniform4iv(gpu.fast2.acmp,1,c->acmp);
        glUniform2f(gpu.fast2.acmp_ref,(float)(c->acmp[3]&255),(float)((c->acmp[3]>>8)&255));
    }
    if(force || memcmp(p->fog,c->fog,sizeof c->fog)!=0)glUniform4fv(gpu.fast2.fog,1,c->fog);
    if(force || memcmp(p->fog_color,c->fog_color,sizeof c->fog_color)!=0)glUniform4fv(gpu.fast2.fog_color,1,c->fog_color);
    if(!gpu.has_last_fast2_tc || gpu.last_fast2_tc_serial!=tc_serial){
        gpu.last_fast2_tc_serial=tc_serial;gpu.has_last_fast2_tc=1;++gpu.prof_tc_uploads;
        glUniform1i(gpu.fast2.tev_n,t->misc[0]);
        glUniformMatrix4fv(gpu.fast2.post0,1,GL_FALSE,&t->tg_post[0][0]);
        glUniformMatrix4fv(gpu.fast2.post1,1,GL_FALSE,&t->tg_post[1][0]);
        glUniformMatrix4fv(gpu.fast2.post2,1,GL_FALSE,&t->tg_post[2][0]);
        glUniform4iv(gpu.fast2.chan,2,&t->chan[0][0]);glUniform4iv(gpu.fast2.chanfn,2,&t->chanfn[0][0]);
        glUniform4fv(gpu.fast2.mat,1,t->mat);glUniform4fv(gpu.fast2.amb,1,t->amb);
        if(t->chan[0][0]!=0 || t->chan[1][0]!=0){
            glUniform4fv(gpu.fast2.lpos,8,&t->lpos[0][0]);glUniform4fv(gpu.fast2.ldir,8,&t->ldir[0][0]);
            glUniform4fv(gpu.fast2.lcos,8,&t->lcos[0][0]);glUniform4fv(gpu.fast2.ldist,8,&t->ldist[0][0]);glUniform4fv(gpu.fast2.lcol,8,&t->lcol[0][0]);
        }
        glUniform4iv(gpu.fast2.cin0,1,&t->cin[0][0]);glUniform4iv(gpu.fast2.ain0,1,&t->ain[0][0]);
        glUniform4iv(gpu.fast2.cop0,1,&t->cop[0][0]);glUniform4iv(gpu.fast2.aop0,1,&t->aop[0][0]);glUniform4iv(gpu.fast2.ord0,1,&t->ord[0][0]);
        glUniform4fv(gpu.fast2.konst0,1,&t->konst[0][0]);
        glUniform4iv(gpu.fast2.cin1,1,&t->cin[1][0]);glUniform4iv(gpu.fast2.ain1,1,&t->ain[1][0]);
        glUniform4iv(gpu.fast2.cop1,1,&t->cop[1][0]);glUniform4iv(gpu.fast2.aop1,1,&t->aop[1][0]);glUniform4iv(gpu.fast2.ord1,1,&t->ord[1][0]);
        glUniform4fv(gpu.fast2.konst1,1,&t->konst[1][0]);
        if(t->misc[0]>2){
            glUniform4iv(gpu.fast2.cin2,1,&t->cin[2][0]);glUniform4iv(gpu.fast2.ain2,1,&t->ain[2][0]);
            glUniform4iv(gpu.fast2.cop2,1,&t->cop[2][0]);glUniform4iv(gpu.fast2.aop2,1,&t->aop[2][0]);glUniform4iv(gpu.fast2.ord2,1,&t->ord[2][0]);
            glUniform4fv(gpu.fast2.konst2,1,&t->konst[2][0]);
        }
        glUniform4fv(gpu.fast2.reg,4,&t->reg[0][0]);
    }
    gpu.last_fast2_dc=*c;gpu.has_last_fast2_dc=1;
}
static void upload_uber(const GxDrawConsts *c,const GxTevConsts *t,unsigned tc_serial,int depth_clamp){
    if(gpu.active_program!=gpu.program){glUseProgram(gpu.program);gpu.active_program=gpu.program;}
    const int force=!gpu.has_last_dc;
    const GxDrawConsts *p=&gpu.last_dc;
    if(force || memcmp(p->proj,c->proj,sizeof c->proj)!=0)glUniformMatrix4fv(gpu.proj,1,GL_FALSE,c->proj);
    if(force || memcmp(p->mv,c->mv,sizeof c->mv)!=0)glUniformMatrix4fv(gpu.mv,1,GL_FALSE,c->mv);
    if(force || memcmp(p->nrm,c->nrm,sizeof c->nrm)!=0)glUniformMatrix4fv(gpu.nrm,1,GL_FALSE,c->nrm);
    if(force || memcmp(p->texmtx,c->texmtx,sizeof c->texmtx)!=0)glUniformMatrix4fv(gpu.texmtx,8,GL_FALSE,&c->texmtx[0][0]);
    if(force || p->mode[0]!=c->mode[0])glUniform1i(gpu.mode,c->mode[0]);
    if(force || p->mode[1]!=c->mode[1])glUniform1i(gpu.ui,c->mode[1]);
    if(force || p->mode[2]!=c->mode[2])glUniform1i(gpu.has_tex,c->mode[2]);
    if(force || p->mode[3]!=c->mode[3])glUniform1i(gpu.uvclamp,c->mode[3]);
    if(force || p->efb_scale[0]!=c->efb_scale[0] || p->efb_scale[1]!=c->efb_scale[1])glUniform2f(gpu.scale,c->efb_scale[0],c->efb_scale[1]);
    if(force || p->tg[0]!=c->tg[0])glUniform1i(gpu.tg[0],c->tg[0]);
    if(force || p->tg[1]!=c->tg[1])glUniform1i(gpu.tg[1],c->tg[1]);
    if(force || p->tg[2]!=c->tg[2])glUniform1i(gpu.tg[2],c->tg[2]);
    if(force || p->tg[3]!=c->tg[3])glUniform1i(gpu.tg[3],c->tg[3]);
    if(force || p->tg2[0]!=c->tg2[0])glUniform1i(gpu.tg[4],c->tg2[0]);
    if(force || p->tg2[2]!=c->tg2[2])glUniform1i(gpu.tg[5],c->tg2[2]);
    if(force || memcmp(p->acmp,c->acmp,sizeof c->acmp)!=0)glUniform4iv(gpu.acmp,1,c->acmp);
    if(force || memcmp(p->tev_c0,c->tev_c0,sizeof c->tev_c0)!=0)glUniform4fv(gpu.c0,1,c->tev_c0);
    if(force || memcmp(p->tev_c1,c->tev_c1,sizeof c->tev_c1)!=0)glUniform4fv(gpu.c1,1,c->tev_c1);
    if(force || memcmp(p->fog,c->fog,sizeof c->fog)!=0)glUniform4fv(gpu.fog,1,c->fog);
    if(force || memcmp(p->fog_color,c->fog_color,sizeof c->fog_color)!=0)glUniform4fv(gpu.fog_color,1,c->fog_color);
    if(force || p->tg2[1]!=c->tg2[1])glUniform1i(gpu.tex_valid,c->tg2[1]);
    if(force || gpu.last_dc_depth_clamp!=depth_clamp){glUniform1i(gpu.depth_clamp_loc,depth_clamp?1:0);gpu.last_dc_depth_clamp=depth_clamp;}
    if(!gpu.has_last_tc || gpu.last_tc_serial!=tc_serial){
        gpu.last_tc_serial=tc_serial;gpu.has_last_tc=1;++gpu.prof_tc_uploads;
        glUniformMatrix4fv(gpu.post,8,GL_FALSE,&t->tg_post[0][0]);
        glUniform4iv(gpu.chan,2,&t->chan[0][0]);glUniform4iv(gpu.chanfn,2,&t->chanfn[0][0]);
        glUniform4fv(gpu.mat,1,t->mat);glUniform4fv(gpu.amb,1,t->amb);
        glUniform4fv(gpu.lpos,8,&t->lpos[0][0]);glUniform4fv(gpu.ldir,8,&t->ldir[0][0]);
        glUniform4fv(gpu.lcos,8,&t->lcos[0][0]);glUniform4fv(gpu.ldist,8,&t->ldist[0][0]);glUniform4fv(gpu.lcol,8,&t->lcol[0][0]);
        glUniform4iv(gpu.cin,8,&t->cin[0][0]);glUniform4iv(gpu.ain,8,&t->ain[0][0]);
        glUniform4iv(gpu.cop,8,&t->cop[0][0]);glUniform4iv(gpu.aop,8,&t->aop[0][0]);glUniform4iv(gpu.ord,8,&t->ord[0][0]);
        glUniform4fv(gpu.konst,8,&t->konst[0][0]);glUniform4fv(gpu.reg,4,&t->reg[0][0]);
        glUniform1i(gpu.tev_n,t->misc[0]);glUniform1i(gpu.ind_on,t->misc[1]);glUniform1i(gpu.ind_n,t->misc[2]);
        if(t->misc[1]){
            glUniform4iv(gpu.iord,4,&t->iord[0][0]);glUniform4fv(gpu.imtx,6,&t->imtx[0][0]);glUniform4iv(gpu.tind,8,&t->tind[0][0]);
        }
    }
    if(t->misc[1]){
        for(unsigned i=0;i<8;++i)glUniform2f(gpu.sizes[i],gpu.bound[i]?(float)gpu.bound[i]->w:1,gpu.bound[i]?(float)gpu.bound[i]->h:1);
    }
    gpu.last_dc=*c;gpu.has_last_dc=1;
}
static void flush_batch(void){
    if(!gpu.batch.active)return;
#ifdef __vita__
    uint64_t t0=sceKernelGetSystemTimeWide();
#endif
    gpu.batch.active=0;
    const PendingBatch *b=&gpu.batch;
    if(b->tier==3)upload_ultra(&b->dc,&b->tc,b->tc_serial,b->depth_clamp,b->u_mode,b->alpha_ref,b->post_mul);
    else if(b->tier==1)upload_fast(&b->dc,&b->tc,b->tc_serial,b->depth_clamp);
    else if(b->tier==2)upload_fast2(&b->dc,&b->tc,b->tc_serial,b->depth_clamp);
    else upload_uber(&b->dc,&b->tc,b->tc_serial,b->depth_clamp);
    if(b->tier==0){
        if(b->has_rects && !gpu.attr7_on){glEnableVertexAttribArray(7);gpu.attr7_on=1;}
        else if(!b->has_rects && gpu.attr7_on){glDisableVertexAttribArray(7);gpu.attr7_on=0;}
    }
    int restore_cull=0;
    if(b->no_cull && gpu.cull_on){glDisable(GL_CULL_FACE);restore_cull=1;}
    if(b->prim==GXD_QUADS){
        glDrawElements(GL_TRIANGLES,(GLsizei)((b->count/4u)*6u),GL_UNSIGNED_INT,(const void *)(uintptr_t)((b->base_vert/4u)*6u*sizeof(uint32_t)));
    } else {
        glDrawArrays(b->prim==GXD_TRISTRIP?GL_TRIANGLE_STRIP:b->prim==GXD_TRIFAN?GL_TRIANGLE_FAN:b->prim==GXD_POINTS?GL_POINTS:GL_TRIANGLES,(GLint)b->base_vert,(GLsizei)b->count);
    }
    if(restore_cull)glEnable(GL_CULL_FACE);
    ++gpu.prof_gdraws;
#ifdef __vita__
    gpu.prof_flush_us+=sceKernelGetSystemTimeWide()-t0;
#endif
}
static void shutdown(void);
static bool init(int width,int height,bool vsync,int msaa){
    if(width!=SMBITA_SCREEN_WIDTH || height!=SMBITA_SCREEN_HEIGHT || msaa){failure("only native display resolution/no MSAA supported");return false;}
    if(gpu.ready)return true;
    FILE *report=gpu.report?gpu.report:stderr;
    if(smbita_vgl_init(report))return false;
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    gpu.program=smbita_gx_create_program(report);if(!gpu.program)return false;
    gpu.fast_program=smbita_gx_create_fast_program(report);
    gpu.fast2_program=smbita_gx_create_fast2_program(report);
    gpu.ultra_program=smbita_gx_create_ultra_program(report);
    glUseProgram(gpu.program);gpu.active_program=gpu.program;
#define LOC(member,name) gpu.member=location(name)
    LOC(proj,"u_projection");LOC(mv,"u_modelview");LOC(nrm,"u_gx_nrm");LOC(texmtx,"u_texmatrix");LOC(post,"u_tg_post");
    LOC(mode,"u_gx_mode");LOC(ui,"u_ui_tev");LOC(has_tex,"u_has_tex");LOC(uvclamp,"u_uvclamp");LOC(scale,"u_efb_scale");
    LOC(fog,"u_fog");LOC(fog_color,"u_fog_color");LOC(acmp,"u_gx_acmp");LOC(c0,"u_tev_c0");LOC(c1,"u_tev_c1");
    LOC(chan,"u_gx_chan");LOC(chanfn,"u_gx_chanfn");LOC(mat,"u_gx_mat");LOC(amb,"u_gx_amb");
    LOC(lpos,"u_gx_lpos");LOC(ldir,"u_gx_ldir");LOC(lcos,"u_gx_lcos");LOC(ldist,"u_gx_ldist");LOC(lcol,"u_gx_lcol");
    LOC(cin,"u_gx_cin");LOC(ain,"u_gx_ain");LOC(cop,"u_gx_cop");LOC(aop,"u_gx_aop");LOC(ord,"u_gx_ord");LOC(konst,"u_gx_konst");LOC(reg,"u_gx_reg");
    LOC(tev_n,"u_gx_tev_n");LOC(ind_on,"u_gx_ind_on");LOC(ind_n,"u_gx_ind_n");LOC(iord,"u_gx_iord");LOC(imtx,"u_gx_imtx");LOC(tind,"u_gx_tind");
    LOC(tex_valid,"u_gx_tex_valid");LOC(depth_clamp_loc,"u_depth_clamp");
#undef LOC
    const char *tg[]={"u_tg_posmask","u_tg_srcsel","u_tg_nrmmask","u_tg_normmask","u_tg_postmask","u_tg_q1mask"};
    for(unsigned i=0;i<6;++i)gpu.tg[i]=location(tg[i]);
    for(unsigned i=0;i<8;++i){char n[32];snprintf(n,sizeof n,"u_texture%u",i);glUniform1i(location(n),(GLint)i);snprintf(n,sizeof n,"u_texture_size%u",i);gpu.sizes[i]=location(n);}
    if(gpu.fast_program){
        glUseProgram(gpu.fast_program);gpu.active_program=gpu.fast_program;
#define FLOC(member,name) gpu.fast.member=glGetUniformLocation(gpu.fast_program,name)
        FLOC(proj,"u_projection");FLOC(mv,"u_modelview");FLOC(nrm,"u_gx_nrm");FLOC(texmtx0,"u_texmatrix0");FLOC(post0,"u_tg_post0");
        FLOC(mode,"u_gx_mode");FLOC(ui,"u_ui_tev");FLOC(has_tex,"u_has_tex");FLOC(tex_valid,"u_gx_tex_valid");FLOC(depth_clamp_loc,"u_depth_clamp");
        FLOC(fog,"u_fog");FLOC(fog_color,"u_fog_color");FLOC(acmp,"u_gx_acmp");FLOC(c0,"u_tev_c0");FLOC(c1,"u_tev_c1");
        FLOC(chan,"u_gx_chan");FLOC(chanfn,"u_gx_chanfn");FLOC(mat,"u_gx_mat");FLOC(amb,"u_gx_amb");
        FLOC(lpos,"u_gx_lpos");FLOC(ldir,"u_gx_ldir");FLOC(lcos,"u_gx_lcos");FLOC(ldist,"u_gx_ldist");FLOC(lcol,"u_gx_lcol");
        FLOC(cin0,"u_gx_cin0");FLOC(ain0,"u_gx_ain0");FLOC(cop0,"u_gx_cop0");FLOC(aop0,"u_gx_aop0");FLOC(ord0,"u_gx_ord0");
        FLOC(konst0,"u_gx_konst0");FLOC(reg,"u_gx_reg");
        for(unsigned i=0;i<6;++i)gpu.fast.tg[i]=glGetUniformLocation(gpu.fast_program,tg[i]);
        glUniform1i(glGetUniformLocation(gpu.fast_program,"u_texture0"),0);
        glUniform1i(glGetUniformLocation(gpu.fast_program,"u_texture1"),1);
        glUniform1i(glGetUniformLocation(gpu.fast_program,"u_texture7"),7);
#undef FLOC
    }
    if(gpu.fast2_program){
        glUseProgram(gpu.fast2_program);gpu.active_program=gpu.fast2_program;
#define F2LOC(member,name) gpu.fast2.member=glGetUniformLocation(gpu.fast2_program,name)
        F2LOC(proj,"u_projection");F2LOC(mv,"u_modelview");F2LOC(nrm,"u_gx_nrm");
        F2LOC(texmtx0,"u_texmatrix0");F2LOC(texmtx1,"u_texmatrix1");F2LOC(texmtx2,"u_texmatrix2");F2LOC(post0,"u_tg_post0");F2LOC(post1,"u_tg_post1");F2LOC(post2,"u_tg_post2");
        F2LOC(tex_valid,"u_gx_tex_valid");F2LOC(tev_n,"u_gx_tev_n");F2LOC(depth_clamp_loc,"u_depth_clamp");
        F2LOC(fog,"u_fog");F2LOC(fog_color,"u_fog_color");F2LOC(acmp,"u_gx_acmp");F2LOC(acmp_ref,"u_acmp_ref");
        F2LOC(chan,"u_gx_chan");F2LOC(chanfn,"u_gx_chanfn");F2LOC(mat,"u_gx_mat");F2LOC(amb,"u_gx_amb");
        F2LOC(lpos,"u_gx_lpos");F2LOC(ldir,"u_gx_ldir");F2LOC(lcos,"u_gx_lcos");F2LOC(ldist,"u_gx_ldist");F2LOC(lcol,"u_gx_lcol");
        F2LOC(cin0,"u_gx_cin0");F2LOC(ain0,"u_gx_ain0");F2LOC(cop0,"u_gx_cop0");F2LOC(aop0,"u_gx_aop0");F2LOC(ord0,"u_gx_ord0");F2LOC(konst0,"u_gx_konst0");
        F2LOC(cin1,"u_gx_cin1");F2LOC(ain1,"u_gx_ain1");F2LOC(cop1,"u_gx_cop1");F2LOC(aop1,"u_gx_aop1");F2LOC(ord1,"u_gx_ord1");F2LOC(konst1,"u_gx_konst1");
        F2LOC(cin2,"u_gx_cin2");F2LOC(ain2,"u_gx_ain2");F2LOC(cop2,"u_gx_cop2");F2LOC(aop2,"u_gx_aop2");F2LOC(ord2,"u_gx_ord2");F2LOC(konst2,"u_gx_konst2");
        F2LOC(reg,"u_gx_reg");
        for(unsigned i=0;i<6;++i)gpu.fast2.tg[i]=glGetUniformLocation(gpu.fast2_program,tg[i]);
        for(unsigned i=0;i<4;++i){char n[32];snprintf(n,sizeof n,"u_texture%u",i);glUniform1i(glGetUniformLocation(gpu.fast2_program,n),(GLint)i);}
#undef F2LOC
    }
    if(gpu.ultra_program){
        glUseProgram(gpu.ultra_program);gpu.active_program=gpu.ultra_program;
#define ULOC(member,name) gpu.ultra.member=glGetUniformLocation(gpu.ultra_program,name)
        ULOC(proj,"u_projection");ULOC(mv,"u_modelview");ULOC(nrm,"u_gx_nrm");ULOC(texmtx0,"u_texmatrix0");ULOC(post0,"u_tg_post0");
        ULOC(mode,"u_gx_mode");ULOC(depth_clamp_loc,"u_depth_clamp");
        ULOC(fog,"u_fog");ULOC(fog_color,"u_fog_color");ULOC(c0,"u_tev_c0");ULOC(c1,"u_tev_c1");ULOC(post_mul,"u_post_mul");
        ULOC(alpha_ref,"u_alpha_ref");ULOC(u_mode,"u_u_mode");
        ULOC(chan,"u_gx_chan");ULOC(chanfn,"u_gx_chanfn");ULOC(mat,"u_gx_mat");ULOC(amb,"u_gx_amb");
        ULOC(lpos,"u_gx_lpos");ULOC(ldir,"u_gx_ldir");ULOC(lcos,"u_gx_lcos");ULOC(ldist,"u_gx_ldist");ULOC(lcol,"u_gx_lcol");
        for(unsigned i=0;i<6;++i)gpu.ultra.tg[i]=glGetUniformLocation(gpu.ultra_program,tg[i]);
        glUniform1i(glGetUniformLocation(gpu.ultra_program,"u_texture0"),0);
        glUniform1i(glGetUniformLocation(gpu.ultra_program,"u_texture1"),1);
#undef ULOC
    }
    glUseProgram(gpu.program);gpu.active_program=gpu.program;
    glGenBuffers(1,&gpu.vbo);glGenBuffers(1,&gpu.rectbo);glGenBuffers(1,&gpu.ebo);
    glBindBuffer(GL_ARRAY_BUFFER,gpu.vbo);
    glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(RING_SLOTS*RING_VERTS_PER_SLOT*GXV_FLOATS*sizeof(float)),NULL,GL_DYNAMIC_DRAW);
    const unsigned offsets[]={0,3,6,10,12,14};const GLint sizes[]={3,3,4,2,2,2};
    const GLsizei stride=(GLsizei)(GXV_FLOATS*sizeof(float));
    for(unsigned i=0;i<6;++i){glEnableVertexAttribArray(i);glVertexAttribPointer(i,sizes[i],GL_FLOAT,GL_FALSE,stride,(const void *)(offsets[i]*sizeof(float)));}
    glBindBuffer(GL_ARRAY_BUFFER,gpu.rectbo);
    glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(RING_SLOTS*RING_VERTS_PER_SLOT*4u*sizeof(float)),NULL,GL_DYNAMIC_DRAW);
    glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,4*sizeof(float),(const void *)0);
    glDisableVertexAttribArray(6);glVertexAttrib2f(6,0,0);
    glDisableVertexAttribArray(7);glVertexAttrib4f(7,0,0,1,1);gpu.attr7_on=0;
    gpu.ring_slot=0;gpu.ring_vert_pos=0;gpu.vbo_slot_ptr=NULL;gpu.rect_slot_ptr=NULL;
    const unsigned total_quads=(RING_SLOTS*RING_VERTS_PER_SLOT)/4u;
    uint32_t *indices=malloc(total_quads*6u*sizeof *indices);
    if(!indices){failure("quad indices allocation");shutdown();return false;}
    for(unsigned q=0;q<total_quads;++q){const unsigned order[]={0,1,2,0,2,3};for(unsigned i=0;i<6;++i)indices[q*6+i]=(uint32_t)(q*4+order[i]);}
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,gpu.ebo);glBufferData(GL_ELEMENT_ARRAY_BUFFER,(GLsizeiptr)(total_quads*6u*sizeof *indices),indices,GL_STATIC_DRAW);free(indices);
    glEnable(GL_DEPTH_TEST);glDepthFunc(GL_LEQUAL);glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);glCullFace(GL_BACK);gpu.cull_on=1;glDisable(GL_BLEND);glDisable(GL_SCISSOR_TEST);
    vglWaitVblankStart(vsync?GL_TRUE:GL_FALSE);vglSetFramebufferStoreLoadMode(0,GL_TRUE,GL_TRUE);
    glClearColor(0,0,0,1);glClearDepthf(1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    vglSwapBuffers(GL_FALSE);glFinish();
    if(!check_gl("init")){shutdown();return false;}
    gpu.ready=1;return true;
}
static GLenum wrap_mode(int mode){return mode==GX_REPEAT?GL_REPEAT:mode==GX_MIRROR?GL_MIRRORED_REPEAT:GL_CLAMP_TO_EDGE;}
static Texture *new_texture(const uint32_t *rgba,int w,int h,int ws,int wt,int mipmap){
    if(w<=0 || h<=0 || w>4096 || h>4096){failure("texture dimensions");return NULL;}
    uint32_t *down_buf=NULL;
    if(mipmap && w>=256 && h>=256 && (w&1)==0 && (h&1)==0){
        const int nw=w>>1,nh=h>>1;
        down_buf=malloc((size_t)nw*(size_t)nh*4u);
        if(down_buf){
            for(int y=0;y<nh;++y){
                const uint32_t *r0=rgba+(size_t)(y*2)*(size_t)w;
                const uint32_t *r1=r0+w;
                uint32_t *dst=down_buf+(size_t)y*(size_t)nw;
                for(int x=0;x<nw;++x){
                    const uint32_t p00=r0[x*2],p01=r0[x*2+1],p10=r1[x*2],p11=r1[x*2+1];
                    const uint32_t rb=(((p00&0x00FF00FFu)+(p01&0x00FF00FFu)+(p10&0x00FF00FFu)+(p11&0x00FF00FFu)+0x00020002u)>>2)&0x00FF00FFu;
                    const uint32_t ga=((((p00>>8)&0x00FF00FFu)+((p01>>8)&0x00FF00FFu)+((p10>>8)&0x00FF00FFu)+((p11>>8)&0x00FF00FFu)+0x00020002u)>>2)&0x00FF00FFu;
                    dst[x]=rb|(ga<<8);
                }
            }
            rgba=down_buf;w=nw;h=nh;
        }
    }
    const size_t npix=(size_t)w*(size_t)h;
    int all_opaque=1,all_1bit=1;
    for(size_t i=0;i<npix;++i){
        const unsigned a=rgba[i]>>24;
        if(a!=255u){all_opaque=0;if(a!=0u){all_1bit=0;break;}}
    }
    const int use_16=(all_opaque || all_1bit);
    size_t bytes=npix*(use_16?2u:4u);if(mipmap)bytes+=bytes/3u;
    if(gpu.bytes+bytes>TEXTURE_BUDGET){free(down_buf);failure("texture budget exceeded");return NULL;}
    Texture *t=calloc(1,sizeof *t);if(!t){free(down_buf);failure("texture record allocation");return NULL;}
    const GLuint prev=gpu.bound[gpu.active_unit]?gpu.bound[gpu.active_unit]->id:0;
    glGenTextures(1,&t->id);glBindTexture(GL_TEXTURE_2D,t->id);
    if(all_opaque){
        uint16_t *tmp=malloc(npix*2u);
        if(tmp){
            for(size_t i=0;i<npix;++i){
                const uint32_t p=rgba[i];
                tmp[i]=(uint16_t)((((p&0xF8u)<<8)) | (((p>>8)&0xFCu)<<3) | (((p>>16)&0xF8u)>>3));
            }
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,w,h,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,tmp);
            free(tmp);
        } else {
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
        }
    } else if(all_1bit){
        uint16_t *tmp=malloc(npix*2u);
        if(tmp){
            for(size_t i=0;i<npix;++i){
                const uint32_t p=rgba[i];
                tmp[i]=(uint16_t)((((p&0xF8u)<<8)) | (((p>>8)&0xF8u)<<3) | (((p>>16)&0xF8u)>>2) | ((p>>31)&1u));
            }
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_SHORT_5_5_5_1,tmp);
            free(tmp);
        } else {
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
        }
    } else {
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
    }
    free(down_buf);
    int is_pot=(w&(w-1))==0 && (h&(h-1))==0;
    int use_mip=mipmap && is_pot;
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,is_pot?wrap_mode(ws):GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,is_pot?wrap_mode(wt):GL_CLAMP_TO_EDGE);
    /* Bilinear mipmaps (GL_LINEAR_MIPMAP_NEAREST) halve SGX543 texture taps vs trilinear. */
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,use_mip?GL_LINEAR_MIPMAP_NEAREST:GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if(use_mip)glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D,prev);
    if(!check_gl("texture create")){glDeleteTextures(1,&t->id);free(t);return NULL;}
    t->w=w;t->h=h;t->mips=use_mip;t->bytes=bytes;t->next=gpu.textures;gpu.textures=t;gpu.bytes+=bytes;++gpu.prof_tex_creates;return t;
}
static void *tex_create(const uint32_t *rgba,int w,int h,int ws,int wt,int mipmap){return new_texture(rgba,w,h,ws,wt,mipmap);}
static void tex_destroy(void *handle){
    flush_batch();
    Texture *t=handle;if(!t)return;
    Texture **p=&gpu.textures;while(*p && *p!=t)p=&(*p)->next;
    if(!*p){failure("unknown texture destruction");return;}
    for(unsigned i=0;i<8;++i)if(gpu.bound[i]==t){glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,0);gpu.bound[i]=NULL;}
    *p=t->next;gpu.bytes-=t->bytes;if(gpu.capture==t)gpu.capture=NULL;glDeleteTextures(1,&t->id);free(t);
}
static void tex_image(void **handle,const uint32_t *rgba,int w,int h){
    flush_batch();
    Texture *t=*handle;
    if(!t){*handle=new_texture(rgba,w,h,GX_CLAMP,GX_CLAMP,0);return;}
    if(w<=0 || h<=0 || w>4096 || h>4096 || gpu.bytes-t->bytes+(uint64_t)w*h*4>TEXTURE_BUDGET){failure("texture resize dimensions/budget");return;}
    const GLuint prev=gpu.bound[gpu.active_unit]?gpu.bound[gpu.active_unit]->id:0;
    glBindTexture(GL_TEXTURE_2D,t->id);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);glBindTexture(GL_TEXTURE_2D,prev);
    if(!check_gl("texture image"))return;
    gpu.bytes-=t->bytes;t->w=w;t->h=h;t->mips=0;t->bytes=(size_t)w*h*4;gpu.bytes+=t->bytes;
}
static void tex_wrap(void *handle,int ws,int wt){
    Texture *t=handle;if(!t)return;
    int is_pot=(t->w&(t->w-1))==0 && (t->h&(t->h-1))==0;
    const GLuint prev=gpu.bound[gpu.active_unit]?gpu.bound[gpu.active_unit]->id:0;
    glBindTexture(GL_TEXTURE_2D,t->id);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,is_pot?wrap_mode(ws):GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,is_pot?wrap_mode(wt):GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D,prev);
}
static void tex_lod(void *handle,int mip,int min,int mag,float lo,float hi,float bias,int aniso){
    (void)lo;(void)hi;(void)aniso;
    /* Cap trilinear to GL_LINEAR_MIPMAP_NEAREST for 2x faster SGX543 texture sampling. */
    static const GLenum filters[]={GL_NEAREST,GL_LINEAR,GL_NEAREST_MIPMAP_NEAREST,GL_LINEAR_MIPMAP_NEAREST,GL_NEAREST_MIPMAP_NEAREST,GL_LINEAR_MIPMAP_NEAREST};
    Texture *t=handle;if(!t)return;if(min<0 || min>5)min=1;
    const GLuint prev=gpu.bound[gpu.active_unit]?gpu.bound[gpu.active_unit]->id:0;
    glBindTexture(GL_TEXTURE_2D,t->id);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,mip&&t->mips?filters[min]:(min&1?GL_LINEAR:GL_NEAREST));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,mag?GL_LINEAR:GL_NEAREST);glTexParameterf(GL_TEXTURE_2D,GL_TEXTURE_LOD_BIAS,bias);glBindTexture(GL_TEXTURE_2D,prev);
}
static void bind_tex(int stage,void *handle){
    if(stage<0 || stage>7)return;
    Texture *t=handle;
    if(gpu.bound[stage]==t)return;
    flush_batch();
    glActiveTexture(GL_TEXTURE0+stage);gpu.active_unit=(unsigned)stage;glBindTexture(GL_TEXTURE_2D,t?t->id:0);gpu.bound[stage]=t;
}
static void viewport(int x,int y,int w,int h){flush_batch();glViewport(x,y,w,h);}
static void scissor(int x,int y,int w,int h){flush_batch();glScissor(x,y,w,h);glEnable(GL_SCISSOR_TEST);}
static void blend(int type,int src,int dst,int op){
    flush_batch();
    if(type==GX_BM_NONE){glDisable(GL_BLEND);return;}
    static const GLenum sources[]={GL_ZERO,GL_ONE,GL_DST_COLOR,GL_ONE_MINUS_DST_COLOR,GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_DST_ALPHA,GL_ONE_MINUS_DST_ALPHA};
    static const GLenum destinations[]={GL_ZERO,GL_ONE,GL_SRC_COLOR,GL_ONE_MINUS_SRC_COLOR,GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_DST_ALPHA,GL_ONE_MINUS_DST_ALPHA};
    GLenum gl_src=(src>=0 && src<=7)?sources[src]:GL_ONE;
    GLenum gl_dst=(dst>=0 && dst<=7)?destinations[dst]:GL_ZERO;
    glEnable(GL_BLEND);glBlendFuncSeparate(gl_src,gl_dst,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation((type==GX_BM_SUBTRACT || op==GX_BM_SUBTRACT)?GL_FUNC_REVERSE_SUBTRACT:GL_FUNC_ADD);
}
static void depth(int compare,int func,int update){
    flush_batch();
    static const GLenum functions[]={GL_NEVER,GL_LESS,GL_EQUAL,GL_LEQUAL,GL_GREATER,GL_NOTEQUAL,GL_GEQUAL,GL_ALWAYS};
    if(func<0 || func>7)func=GX_LEQUAL;
    glEnable(GL_DEPTH_TEST);glDepthFunc(functions[compare?func:GX_ALWAYS]);glDepthMask(update?GL_TRUE:GL_FALSE);
}
static void cull(int mode){
    flush_batch();
    if(mode==GX_CULL_NONE){glDisable(GL_CULL_FACE);gpu.cull_on=0;}
    else{glEnable(GL_CULL_FACE);gpu.cull_on=1;glCullFace(mode==GX_CULL_FRONT?GL_FRONT:mode==GX_CULL_BACK?GL_BACK:GL_FRONT_AND_BACK);}
}
static void clear(const int *rect,uint32_t rgba,float z,int force){
    flush_batch();
    GLboolean sc=glIsEnabled(GL_SCISSOR_TEST),dm=GL_TRUE,cm[4]={GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE};GLint box[4]={0,0,SMBITA_SCREEN_WIDTH,SMBITA_SCREEN_HEIGHT};
    glGetBooleanv(GL_DEPTH_WRITEMASK,&dm);glGetBooleanv(GL_COLOR_WRITEMASK,cm);glGetIntegerv(GL_SCISSOR_BOX,box);
    if(force){glDepthMask(GL_TRUE);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);}
    if(rect){glScissor(rect[0],rect[1],rect[2],rect[3]);glEnable(GL_SCISSOR_TEST);}else glDisable(GL_SCISSOR_TEST);
    glClearColor((rgba>>24)/255.0f,((rgba>>16)&255)/255.0f,((rgba>>8)&255)/255.0f,(rgba&255)/255.0f);glClearDepthf(z);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);glScissor(box[0],box[1],box[2],box[3]);if(sc)glEnable(GL_SCISSOR_TEST);else glDisable(GL_SCISSOR_TEST);
    if(force){glDepthMask(dm);glColorMask(cm[0],cm[1],cm[2],cm[3]);}
}
static void draw(const GxDrawCall *d){
    if(!gpu.ready || !d || !d->dc || !d->tc || !d->verts || d->nverts<=0 || d->nverts>GX_MAX_BATCH_VERTS){failure("invalid draw");return;}
    if(d->prim<GXD_TRIANGLES || d->prim>GXD_POINTS || (d->prim==GXD_QUADS && d->nverts%4)){failure("primitive/count");return;}
#ifdef __vita__
    uint64_t _dr_t0=sceKernelGetSystemTimeWide();
    uint64_t _fl_before=gpu.prof_flush_us;
#endif
    if(d->dc->mode[0]==0 || d->dc->mode[1]!=0)++gpu.prof_ui;
    else if(d->tc->misc[1]!=0)++gpu.prof_ind;
    else if(d->tc->misc[0]==1)++gpu.prof_t1;
    else if(d->tc->misc[0]==2)++gpu.prof_t2;
    else ++gpu.prof_t3p;
    int u_mode=0;float alpha_ref=-1.0f,post_mul[4]={1.0f,1.0f,1.0f,1.0f};
    const int tier=select_tier(d,&u_mode,&alpha_ref,post_mul);
    const int has_rects=(tier==0 && d->rects!=NULL);
    if(tier==3)++gpu.prof_ultra_draws;
    else if(tier==1)++gpu.prof_fast_draws;
    else if(tier==2)++gpu.prof_fast2_draws;
    else ++gpu.prof_uber_draws;
    map_ring_slot();
    if(!gpu.vbo_slot_ptr)return;
    const int mergeable=(d->prim==GXD_TRISTRIP || d->prim==GXD_TRIANGLES || d->prim==GXD_QUADS);
    const unsigned extra=(gpu.batch.active && d->prim==GXD_TRISTRIP)?((gpu.batch.count & 1u)?3u:2u):0u;
    const unsigned need=(unsigned)d->nverts+extra;
    if(gpu.batch.active && mergeable &&
       gpu.batch.prim==d->prim && gpu.batch.tier==tier &&
       gpu.batch.u_mode==u_mode && gpu.batch.alpha_ref==alpha_ref &&
       memcmp(gpu.batch.post_mul,post_mul,4*sizeof(float))==0 &&
       gpu.batch.depth_clamp==(d->depth_clamp?1:0) && gpu.batch.no_cull==(d->no_cull?1:0) &&
       gpu.batch.has_rects==has_rects && gpu.batch.tc_serial==d->tc_serial &&
       gpu.ring_vert_pos+need<=RING_VERTS_PER_SLOT &&
       memcmp(&gpu.batch.dc,d->dc,sizeof *d->dc)==0){
        float *vdst=gpu.vbo_slot_ptr+(size_t)gpu.ring_vert_pos*GXV_FLOATS;
        if(extra){
            memcpy(vdst,gpu.batch.last_vert,GXV_FLOATS*sizeof(float));vdst+=GXV_FLOATS;
            if(extra==3u){memcpy(vdst,gpu.batch.last_vert,GXV_FLOATS*sizeof(float));vdst+=GXV_FLOATS;}
            memcpy(vdst,d->verts,GXV_FLOATS*sizeof(float));vdst+=GXV_FLOATS;
        }
        memcpy(vdst,d->verts,(size_t)d->nverts*GXV_FLOATS*sizeof(float));
        if(has_rects && gpu.rect_slot_ptr){
            float *rdst=gpu.rect_slot_ptr+(size_t)gpu.ring_vert_pos*4u;
            if(extra){for(unsigned e=0;e<extra;++e){memcpy(rdst,d->rects,4u*sizeof(float));rdst+=4u;}}
            memcpy(rdst,d->rects,(size_t)d->nverts*4u*sizeof(float));
        }
        memcpy(gpu.batch.last_vert,d->verts+(size_t)(d->nverts-1)*GXV_FLOATS,GXV_FLOATS*sizeof(float));
        gpu.batch.count+=need;
        gpu.ring_vert_pos+=need;
        gpu.cur_fverts+=need;
        ++gpu.draws;++gpu.prof_draws;
#ifdef __vita__
        gpu.prof_draw_us+=(sceKernelGetSystemTimeWide()-_dr_t0)-(gpu.prof_flush_us-_fl_before);
#endif
        return;
    }
    flush_batch();
    if(d->prim==GXD_QUADS)gpu.ring_vert_pos=(gpu.ring_vert_pos+3u)&~3u;
    if(gpu.ring_vert_pos+(unsigned)d->nverts>RING_VERTS_PER_SLOT){gpu.ring_vert_pos=0;++gpu.prof_wraps;}
    const unsigned base_vert=gpu.ring_slot*RING_VERTS_PER_SLOT+gpu.ring_vert_pos;
    memcpy(gpu.vbo_slot_ptr+(size_t)gpu.ring_vert_pos*GXV_FLOATS,d->verts,(size_t)d->nverts*GXV_FLOATS*sizeof(float));
    if(has_rects && gpu.rect_slot_ptr){
        memcpy(gpu.rect_slot_ptr+(size_t)gpu.ring_vert_pos*4u,d->rects,(size_t)d->nverts*4u*sizeof(float));
    }
    gpu.ring_vert_pos+=(unsigned)d->nverts;
    gpu.cur_fverts+=(unsigned)d->nverts;
    gpu.batch.active=1;
    gpu.batch.prim=d->prim;
    gpu.batch.tier=tier;
    gpu.batch.u_mode=u_mode;
    gpu.batch.alpha_ref=alpha_ref;
    memcpy(gpu.batch.post_mul,post_mul,4*sizeof(float));
    gpu.batch.depth_clamp=d->depth_clamp?1:0;
    gpu.batch.no_cull=d->no_cull?1:0;
    gpu.batch.has_rects=has_rects;
    gpu.batch.base_vert=base_vert;
    gpu.batch.count=(unsigned)d->nverts;
    gpu.batch.tc_serial=d->tc_serial;
    gpu.batch.dc=*d->dc;
    if(!gpu.has_batch_tc || gpu.batch_tc_serial!=d->tc_serial){
        gpu.batch.tc=*d->tc;
        gpu.batch_tc_serial=d->tc_serial;
        gpu.has_batch_tc=1;
    }
    memcpy(gpu.batch.last_vert,d->verts+(size_t)(d->nverts-1)*GXV_FLOATS,GXV_FLOATS*sizeof(float));
    if(!mergeable)flush_batch();
    ++gpu.draws;++gpu.prof_draws;
#ifdef __vita__
    gpu.prof_draw_us+=(sceKernelGetSystemTimeWide()-_dr_t0)-(gpu.prof_flush_us-_fl_before);
#endif
}
static int read_pixels(int x,int y,int w,int h,int z,void *out){
    flush_batch();
    if(z){failure("depth readback not implemented");return 0;}
    if(!out || w<=0 || h<=0 || w>SMBITA_SCREEN_WIDTH || h>SMBITA_SCREEN_HEIGHT || x<0 || y<0 || x>SMBITA_SCREEN_WIDTH-w || y>SMBITA_SCREEN_HEIGHT-h)return 0;
    ++gpu.prof_reads;
    glFinish();
    glReadPixels(x,y,w,h,GL_RGBA,GL_UNSIGNED_BYTE,out);
    return check_gl("readback");
}
static int read_pixels_box(int x,int y,int w,int h,int dw,int dh,void *out){
    (void)x;(void)y;(void)w;(void)h;
    if(!out || dw<=0 || dh<=0)return 0;
    ++gpu.prof_reads;
    memset(out,0,(size_t)dw*(size_t)dh*4u);
    return 1;
}
static uint64_t copy_tex(void **handle,int x,int y,int w,int h,int dw,int dh,int cf){
    (void)cf;
    if(!gpu.ready || !handle || w<=0 || h<=0 || dw<=0 || dh<=0 || dw>4096 || dh>4096)return 0;
#ifdef __vita__
    uint64_t _cp_t0=sceKernelGetSystemTimeWide();
#endif
    if(x<0){w+=x;x=0;}
    if(y<0){h+=y;y=0;}
    if(x+w>SMBITA_SCREEN_WIDTH)w=SMBITA_SCREEN_WIDTH-x;
    if(y+h>SMBITA_SCREEN_HEIGHT)h=SMBITA_SCREEN_HEIGHT-y;
    if(w<=0 || h<=0)return 0;
    Texture *t=*handle;
    size_t bytes=(size_t)dw*(size_t)dh*4u;
    if(t && t->w==dw && t->h==dh && t->last_copy_frame!=0u &&
       (gpu.prof_frames+1u-t->last_copy_frame)<4u){
        uint64_t ticket=++gpu.copy_ticket;
        if(!ticket)ticket=++gpu.copy_ticket;
        gpu.copy_sizes[ticket & 7u]=bytes;
        return ticket;
    }
    flush_batch();
    const GLuint prev=gpu.bound[gpu.active_unit]?gpu.bound[gpu.active_unit]->id:0;
    if(!t){
        if(gpu.bytes+bytes>TEXTURE_BUDGET)return 0;
        t=calloc(1,sizeof *t);if(!t)return 0;
        glGenTextures(1,&t->id);glBindTexture(GL_TEXTURE_2D,t->id);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,dw,dh,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D,prev);
        t->w=dw;t->h=dh;t->mips=0;t->bytes=bytes;t->next=gpu.textures;gpu.textures=t;gpu.bytes+=bytes;
        *handle=t;
    } else if(t->w!=dw || t->h!=dh){
        if(gpu.bytes-t->bytes+bytes>TEXTURE_BUDGET)return 0;
        glBindTexture(GL_TEXTURE_2D,t->id);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,dw,dh,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        glBindTexture(GL_TEXTURE_2D,prev);
        gpu.bytes-=t->bytes;t->w=dw;t->h=dh;t->mips=0;t->bytes=bytes;gpu.bytes+=bytes;
    }
    if(!gpu.copy_fbo)glGenFramebuffers(1,&gpu.copy_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,gpu.copy_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,t->id,0);
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    /* GPU-only hardware blit from live backbuffer into FBO texture (zero CPU stall, right-side up). */
    glBlitNamedFramebuffer(0,gpu.copy_fbo,x,y,x+w,y+h,0,0,dw,dh,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    t->last_copy_frame=gpu.prof_frames+1u;
    ++gpu.prof_reads;
#ifdef __vita__
    gpu.prof_copy_us+=sceKernelGetSystemTimeWide()-_cp_t0;
#endif
    uint64_t ticket=++gpu.copy_ticket;
    if(!ticket)ticket=++gpu.copy_ticket;
    gpu.copy_sizes[ticket & 7u]=bytes;
    return ticket;
}
static int copy_tex_result(uint64_t ticket,void *raw,void *conv,int wait){
    (void)conv;
    if(wait<0)return -1;
    if(wait==0)return 0;
    if(raw)memset(raw,0,gpu.copy_sizes[ticket & 7u]);
    return 1;
}
static int read_frame(unsigned char **rgb,int *w,int *h){
    const size_t n=(size_t)SMBITA_SCREEN_WIDTH*SMBITA_SCREEN_HEIGHT;if(!rgb || !w || !h)return 0;
    if(!gpu.frame)gpu.frame=malloc(n*3);if(!gpu.rgba)gpu.rgba=malloc(n*4);
    if(!gpu.frame || !gpu.rgba || !read_pixels(0,0,SMBITA_SCREEN_WIDTH,SMBITA_SCREEN_HEIGHT,0,gpu.rgba))return 0;
    for(unsigned y=0;y<SMBITA_SCREEN_HEIGHT;++y)for(unsigned x=0;x<SMBITA_SCREEN_WIDTH;++x)memcpy(gpu.frame+(y*SMBITA_SCREEN_WIDTH+x)*3,gpu.rgba+((SMBITA_SCREEN_HEIGHT-1-y)*SMBITA_SCREEN_WIDTH+x)*4,3);
    *rgb=gpu.frame;*w=SMBITA_SCREEN_WIDTH;*h=SMBITA_SCREEN_HEIGHT;return 1;
}
static int capture(void){failure("desktop overlay capture not integrated");return 0;}
static void restore(float brightness){(void)brightness;failure("desktop overlay restore not integrated");}
static void begin_frame(void){map_ring_slot();}
static void resize(int w,int h){if(w!=SMBITA_SCREEN_WIDTH || h!=SMBITA_SCREEN_HEIGHT)failure("resize away from native resolution");}
static void present(void){
    flush_batch();
    unmap_ring_slot();
#ifdef __vita__
    uint64_t t_sw0=sceKernelGetSystemTimeWide();
#endif
    vglSwapBuffers(GL_FALSE);
#ifdef __vita__
    gpu.prof_swap_us+=sceKernelGetSystemTimeWide()-t_sw0;
#endif
    gpu.ring_slot=(gpu.ring_slot+1u)%RING_SLOTS;
    gpu.ring_vert_pos=0;
    if(gpu.cur_fverts>gpu.prof_max_fverts)gpu.prof_max_fverts=gpu.cur_fverts;
    gpu.cur_fverts=0;
    ++gpu.prof_frames;
#ifdef __vita__
    gpu.prof_tk_us+=g_some_perf_timer10;
    gpu.prof_po_us+=g_some_perf_timer12;
    gpu.prof_ui_us+=g_some_perf_timer14;
    if((gpu.prof_frames % 30u)==0u){
        uint64_t now=sceKernelGetSystemTimeWide();
        double ms_tot=gpu.prof_last_us?(double)(now-gpu.prof_last_us)/(30.0*1000.0):0.0;
        double ms_sw=(double)gpu.prof_swap_us/(30.0*1000.0);
        double ms_cpu=ms_tot>ms_sw?(ms_tot-ms_sw):0.0;
        double ms_fl=(double)gpu.prof_flush_us/(30.0*1000.0);
        double ms_dr=(double)gpu.prof_draw_us/(30.0*1000.0);
        double ms_gxc=(double)g_smbita_prof_gxc_us/(30.0*1000.0);
        double ms_dl=(double)g_smbita_prof_dl_us/(30.0*1000.0);
        double ms_au=(double)g_smbita_prof_au_us/(30.0*1000.0);
        double ms_tv=(double)g_smbita_prof_tev_us/(30.0*1000.0);
        double ms_cp=(double)gpu.prof_copy_us/(30.0*1000.0);
        double ms_tk=(double)gpu.prof_tk_us/(30.0*1000.0);
        double ms_po=(double)gpu.prof_po_us/(30.0*1000.0);
        double ms_ui=(double)gpu.prof_ui_us/(30.0*1000.0);
        gpu.prof_last_us=now;
        FILE *pf=fopen(SMBITA_DATA_DIR "/frame_prof.txt","a");
        if(pf){
            fprintf(pf,"frame=%u tot=%.2f cpu=%.2f sw=%.2f tk=%.2f po=%.2f ui=%.2f tv=%.2f cp=%.2f fl=%.2f dr=%.2f gxc=%.2f dl=%.2f au=%.2f draws=%.1f gdraws=%.1f f2=%.1f u0=%.1f rd=%u maxv=%u\n",
                gpu.prof_frames,ms_tot,ms_cpu,ms_sw,ms_tk,ms_po,ms_ui,ms_tv,ms_cp,ms_fl,ms_dr,ms_gxc,ms_dl,ms_au,
                gpu.prof_draws/30.0,gpu.prof_gdraws/30.0,gpu.prof_fast2_draws/30.0,gpu.prof_uber_draws/30.0,
                gpu.prof_reads,gpu.prof_max_fverts);
            fclose(pf);
        }
        gpu.prof_draws=0;gpu.prof_gdraws=0;gpu.prof_ultra_draws=0;gpu.prof_fast_draws=0;gpu.prof_fast2_draws=0;gpu.prof_uber_draws=0;gpu.prof_tc_uploads=0;gpu.prof_tex_creates=0;gpu.prof_reads=0;
        gpu.prof_ui=0;gpu.prof_t1=0;gpu.prof_t2=0;gpu.prof_t3p=0;gpu.prof_ind=0;gpu.prof_wraps=0;gpu.prof_max_fverts=0;
        gpu.prof_swap_us=0;gpu.prof_draw_us=0;gpu.prof_flush_us=0;gpu.prof_copy_us=0;gpu.prof_tk_us=0;gpu.prof_po_us=0;gpu.prof_ui_us=0;
        g_smbita_prof_gxc_us=0;g_smbita_prof_dl_us=0;g_smbita_prof_au_us=0;g_smbita_prof_tev_us=0;
    }
#endif
}
static void vsync(int on){vglWaitVblankStart(on?GL_TRUE:GL_FALSE);}
static void shutdown(void){
    flush_batch();unmap_ring_slot();
    glFinish();while(gpu.textures)tex_destroy(gpu.textures);
    glUseProgram(0);gpu.active_program=0;
    if(gpu.program)glDeleteProgram(gpu.program);if(gpu.fast_program)glDeleteProgram(gpu.fast_program);if(gpu.fast2_program)glDeleteProgram(gpu.fast2_program);if(gpu.ultra_program)glDeleteProgram(gpu.ultra_program);
    if(gpu.vbo)glDeleteBuffers(1,&gpu.vbo);if(gpu.rectbo)glDeleteBuffers(1,&gpu.rectbo);if(gpu.ebo)glDeleteBuffers(1,&gpu.ebo);
    if(gpu.copy_fbo){glDeleteFramebuffers(1,&gpu.copy_fbo);gpu.copy_fbo=0;}
    free(gpu.frame);free(gpu.rgba);gpu.frame=gpu.rgba=NULL;gpu.program=gpu.fast_program=gpu.fast2_program=gpu.ultra_program=gpu.vbo=gpu.rectbo=gpu.ebo=0;gpu.ready=0;
}
/* Name retained because gx_core selects this symbol; implementation is native. */
const GxGpu gx_gpu_gl={
    .name="VitaGL native",.init=init,.shutdown=shutdown,.begin_frame=begin_frame,.resize=resize,.present=present,.set_vsync=vsync,
    .set_viewport=viewport,.set_scissor=scissor,.set_blend=blend,.set_depth=depth,.set_cull=cull,.clear=clear,
    .tex_create=tex_create,.tex_image=tex_image,.tex_wrap=tex_wrap,.tex_lod=tex_lod,.tex_destroy=tex_destroy,.bind_tex=bind_tex,.draw=draw,
    .read_pixels=read_pixels,.read_pixels_box=read_pixels_box,.copy_tex=copy_tex,.copy_tex_result=copy_tex_result,.read_frame=read_frame,.capture=capture,.restore=restore
};
