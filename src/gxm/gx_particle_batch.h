#ifndef SMBITA_GX_PARTICLE_BATCH_H
#define SMBITA_GX_PARTICLE_BATCH_H
#include "gx_gpu.h"
#include <math.h>
#include <string.h>
enum { PARTICLE_PIPELINE=1,PARTICLE_GEOMETRY,PARTICLE_TEXGEN,PARTICLE_LIGHTING,PARTICLE_REASONS };
static inline float smbita_particle_clamp(float x) {return fminf(1.0f,fmaxf(0.0f,x));}
static inline float smbita_particle_dot(const float *a,const float *b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
static inline int smbita_particle_finite(float x) {uint32_t b;memcpy(&b,&x,4);return (b&0x7f800000u)!=0x7f800000u;}
static inline void smbita_particle_multiply(const float *m,const float *v,float w,float *out) {
    for(unsigned a=0;a<3;++a)out[a]=m[a]*v[0]+m[4+a]*v[1]+m[8+a]*v[2]+m[12+a]*w;
}
static inline int smbita_particle_light(const GxTevConsts *t,unsigned channel,const float *vertex,
                                       const float *pos,const float *normal,float *out) {
    const float *mat=t->chan[channel][1]?vertex:t->mat;
    if(!t->chan[channel][0]) {memcpy(out,mat,16);return 1;}
    const float *ambient=t->chan[channel][2]?vertex:t->amb;
    float acc[4];memcpy(acc,ambient,sizeof acc);
    unsigned mask=(unsigned)t->chan[channel][3]&255u;
    int diffuse=t->chanfn[channel][0]&3,attenuation=t->chanfn[channel][1]&3;
    for(unsigned light=0;light<8;++light)if(mask&(1u<<light)) {
        float l[3];for(unsigned a=0;a<3;++a)l[a]=t->lpos[light][a]-pos[a];
        float d2=smbita_particle_dot(l,l);if(!smbita_particle_finite(d2))return 0;
        float distance=sqrtf(d2),denom=fmaxf(distance,1e-6f);
        for(unsigned a=0;a<3;++a)l[a]/=denom;
        float nl=smbita_particle_dot(l,normal);
        float diff=diffuse==0?1.0f:diffuse==1?nl:fmaxf(nl,0.0f),attn=1.0f;
        if(attenuation==0 || attenuation==1) {
            float cs=attenuation==1?fmaxf(0.0f,smbita_particle_dot(l,t->ldir[light])):
                nl>=0?fmaxf(0.0f,smbita_particle_dot(normal,t->ldir[light])):0.0f;
            const float *a=t->lcos[light],*k=t->ldist[light];
            float denominator=attenuation==1?k[0]+k[1]*distance+k[2]*d2:k[0]+k[1]*cs+k[2]*cs*cs;
            attn=fmaxf(0.0f,a[0]+a[1]*cs+a[2]*cs*cs)/fmaxf(denominator,1e-6f);
        }
        for(unsigned a=0;a<4;++a)acc[a]+=diff*attn*t->lcol[light][a];
    }
    for(unsigned a=0;a<4;++a){
        if(!smbita_particle_finite(mat[a]) || !smbita_particle_finite(acc[a]))return 0;
        out[a]=mat[a]*smbita_particle_clamp(acc[a]);if(!smbita_particle_finite(out[a]))return 0;
    }
    return 1;
}
/* Registered confetti only. Bake the existing vertex lighting and complete
 * projective coordinates, retaining normalise/post-matrix and q=1 rules.
 * Projective division stays in the original fragment shader. CPU staging is
 * copied into the existing fenced ring; GPU arithmetic may round differently. */
static inline int smbita_particle_prepare(const GxDrawCall *input,unsigned tc_mask,
        GxDrawCall *output,GxDrawConsts *constants,GxTevConsts *tev,float vertices[36*16],int *alpha_one) {
    const GxDrawConsts *c=input->dc;const GxTevConsts *t=input->tc;
    if(!c->mode[0] || c->mode[1] || input->rects)return PARTICLE_PIPELINE;
    if(input->nverts<3 || input->nverts>12 || c->mv[3]!=0 || c->mv[7]!=0 || c->mv[11]!=0 || c->mv[15]!=1)
        return PARTICLE_GEOMETRY;
    if(tc_mask&~7u)return PARTICLE_TEXGEN;
    unsigned triangles;
    if(input->prim==GXD_TRIANGLES) {if(input->nverts%3)return PARTICLE_GEOMETRY;triangles=input->nverts/3;}
    else if(input->prim==GXD_TRISTRIP || input->prim==GXD_TRIFAN) triangles=input->nverts-2;
    else if(input->prim==GXD_QUADS) {if(input->nverts%4)return PARTICLE_GEOMETRY;triangles=input->nverts/2;}
    else return PARTICLE_GEOMETRY;
    /* Static draw sources can live in GPU CDRAM. Read the small source block
     * ONCE with a bulk copy; every lighting/texgen reread must hit cached RAM.
     * The first hardware batch test spent 1.67 ms/frame preparing 68 particles
     * while the arithmetic loop repeatedly fetched those uncached vertices. */
    float source[12*16],unique[12*16];
    memcpy(source,input->verts,(size_t)input->nverts*16*sizeof(float));
    *alpha_one=1;
    for(unsigned i=0;i<(unsigned)input->nverts;++i) {
        const float *v=source+i*16;float *dst=unique+i*16;memcpy(dst,v,64);
        float position[3],normal[3],lit0[4],lit1[4];
        smbita_particle_multiply(c->mv,v,1,position);
        smbita_particle_multiply(c->nrm,v+3,0,normal);
        float n2=smbita_particle_dot(normal,normal);
        if(!smbita_particle_finite(n2))return PARTICLE_LIGHTING;
        if(n2>0){float inv=1.0f/sqrtf(n2);for(unsigned a=0;a<3;++a)normal[a]*=inv;}
        else {normal[0]=normal[1]=0;normal[2]=1;}
        if(!smbita_particle_light(t,0,v+6,position,normal,lit0) ||
           !smbita_particle_light(t,1,v+6,position,normal,lit1))return PARTICLE_LIGHTING;
        memcpy(dst,position,12);memcpy(dst+6,lit0,12);dst[9]=lit1[3];*alpha_one &= dst[9]==1.0f;
        for(unsigned coord=0;coord<3;++coord)if(tc_mask&(1u<<coord)) {
            float value[3];unsigned bit=1u<<coord;
            if((unsigned)c->tg[0]&bit)smbita_particle_multiply(c->texmtx[coord],v,1,value);
            else if((unsigned)c->tg[2]&bit)smbita_particle_multiply(c->texmtx[coord],v+3,1,value);
            else {
                unsigned select=((unsigned)c->tg[1]>>(2*coord))&3u;
                const float *uv=v+(select==1?12:select==2?14:10);
                float input_uv[3]={uv[0],uv[1],0};
                smbita_particle_multiply(c->texmtx[coord],input_uv,1,value);
            }
            if(((unsigned)c->tg[0]|(unsigned)c->tg[2])&bit) {
                if((unsigned)c->tg2[2]&bit)value[2]=1;
                if(!((unsigned)c->tg[0]&bit) && ((unsigned)c->tg[2]&bit)) {
                    if((unsigned)c->tg[3]&bit){float l2=smbita_particle_dot(value,value);if(l2>0){float inv=1.0f/sqrtf(l2);for(unsigned a=0;a<3;++a)value[a]*=inv;}}
                    if((unsigned)c->tg2[0]&bit){float post[3];smbita_particle_multiply(t->tg_post[coord],value,1,post);memcpy(value,post,12);}
                }
            }
            for(unsigned a=0;a<3;++a)if(!smbita_particle_finite(value[a]))return PARTICLE_TEXGEN;
            memcpy(dst+(coord==0?3:coord==1?10:13),value,12);
        }
    }
    for(unsigned i=0;i<triangles;++i) for(unsigned j=0;j<3;++j) {
        unsigned at=i*3+j;
        if(input->prim==GXD_TRISTRIP) at=i+(j==2?2:((i&1)?1-j:j));
        else if(input->prim==GXD_TRIFAN) at=j?i+j:0;
        else if(input->prim==GXD_QUADS) {static const unsigned q[6]={0,1,2,0,2,3};at=(i/2)*4+q[(i%2)*3+j];}
        memcpy(vertices+(i*3+j)*16,unique+at*16,64);
    }
    *constants=*c;*tev=*t;
    memset(constants->mv,0,sizeof constants->mv);memset(constants->nrm,0,sizeof constants->nrm);
    constants->mv[0]=constants->mv[5]=constants->mv[10]=constants->mv[15]=1;
    constants->nrm[0]=constants->nrm[5]=constants->nrm[10]=constants->nrm[15]=1;
    memset(constants->texmtx,0,sizeof constants->texmtx);memset(tev->tg_post,0,sizeof tev->tg_post);
    memset(tev->chan,0,sizeof tev->chan);memset(tev->chanfn,0,sizeof tev->chanfn);
    tev->chan[0][1]=tev->chan[1][1]=1;
    memset(tev->mat,0,sizeof tev->mat);memset(tev->amb,0,sizeof tev->amb);
    memset(tev->lpos,0,sizeof tev->lpos);memset(tev->ldir,0,sizeof tev->ldir);
    memset(tev->lcos,0,sizeof tev->lcos);memset(tev->ldist,0,sizeof tev->ldist);memset(tev->lcol,0,sizeof tev->lcol);
    *output=*input;output->dc=constants;output->tc=tev;output->verts=vertices;
    output->prim=GXD_TRIANGLES;output->nverts=triangles*3;
    return 0;
}
#endif
