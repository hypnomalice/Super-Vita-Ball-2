/* Exercises upstream batching/transforms/texture decode through native GxGpu. */
#include "render.h"
#include "gx_gpu.h"
#include "gx_vitagl.h"
#include <vitaGL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
extern void g_something_with_GXSetProjectionv(const Mtx44,int);
extern void GXSetCurrentMtx(int);
extern void GXLoadTexObj(GXTexObj *,int);
extern void GXInitTexObjLOD(GXTexObj *,int,int,float,float,float,int,int,int);
extern void (*pc_tex_mem_freed_hook)(const void *,uint32_t);
static unsigned checks,failures;
static void sample(FILE *report,int x,int y,int r,int g,int b){
    unsigned char p[4]={0};++checks;
    if(!gx_gpu_gl.read_pixels(x,y,1,1,0,p) || abs(p[0]-r)>2 || abs(p[1]-g)>2 || abs(p[2]-b)>2){
        ++failures;fprintf(report,"GX backend pixel FAILED %d,%d actual=%u,%u,%u,%u expected=%d,%d,%d\n",x,y,p[0],p[1],p[2],p[3],r,g,b);
    }
}
static void quad(float left,float top,float right,float bottom,float z,int red,int green,int blue){
    const float p[4][2]={{left,top},{right,top},{right,bottom},{left,bottom}};
    GXBegin(0x80,0,4);
    for(unsigned i=0;i<4;++i){GXPosition3f32(p[i][0],p[i][1],z);GXColor4u8((uint8_t)red,(uint8_t)green,(uint8_t)blue,255);}
    GXEnd();
}
static void textured_quad(void){
    const float p[4][4]={{80,60,0,0},{560,60,1,0},{560,420,1,1},{80,420,0,1}};
    GXBegin(0x80,0,4);
    for(unsigned i=0;i<4;++i){GXPosition3f32(p[i][0],p[i][1],-1);GXColor4u8(255,255,255,255);GXTexCoord2f32(p[i][2],p[i][3]);}
    GXEnd();render_end_frame();
}
int smbita_backend_probe(FILE *report){
    smbita_gx_set_report(report);checks=failures=0;
    if(!render_init("vita",960,544,false,0)){fprintf(report,"GX backend init FAILED\n");return 1;}
    render_resize(960,544);
    /* Render to a private target while testing color and depth. */
    GLuint target=0,framebuffer=0;glGenTextures(1,&target);glBindTexture(GL_TEXTURE_2D,target);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,960,544,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glGenFramebuffers(1,&framebuffer);glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){fprintf(report,"GX backend target FAILED\n");return 1;}
    glReadBuffer(GL_COLOR_ATTACHMENT0);vglSetFramebufferStoreLoadMode(framebuffer,GL_TRUE,GL_TRUE);
    Mtx44 projection={0};Mtx model;MTXIdentity(model);C_MTXOrtho(projection,0,480,0,640,0.1f,100);
    g_something_with_GXSetProjectionv(projection,1);GXLoadPosMtxImm(model,0);GXSetCurrentMtx(0);
    GXSetViewport(0,0,640,480,0,1);GXSetCullMode(GX_CULL_NONE);GXSetBlendMode(GX_BM_NONE,0,0,0);
    GXSetZMode(1,GX_LESS,1);
    render_begin_frame();gx_gpu_gl.clear(NULL,0x102030FF,1,1);
    quad(80,60,560,420,-10,192,64,128);render_end_frame();
    sample(report,480,272,192,64,128);sample(report,480,272,192,64,128);sample(report,350,180,192,64,128);sample(report,650,360,192,64,128);sample(report,20,272,16,32,48);
    /* Farther geometry must fail depth comparison; nearer must replace it. */
    quad(80,60,560,420,-50,0,255,0);render_end_frame();sample(report,480,272,192,64,128);
    quad(80,60,560,420,-1,0,0,255);render_end_frame();sample(report,480,272,0,0,255);
    /* Real GameCube tiled RGBA8 planes, decoded by original gx_core.c. */
    unsigned char image[64]={0};
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){unsigned i=y*4+x;
        int r=y<2?(x<2?255:0):(x<2?0:255);int g=x<2?0:255;int b=y<2?0:255;
        image[i*2]=255;image[i*2+1]=(unsigned char)r;image[32+i*2]=(unsigned char)g;image[33+i*2]=(unsigned char)b;
    }
    GXTexObj object={0};GXInitTexObj(&object,image,4,4,GX_TF_RGBA8,GX_CLAMP,GX_CLAMP,0);
    GXInitTexObjLOD(&object,0,0,0,0,0,0,0,0);GXLoadTexObj(&object,0);GXSetZMode(0,GX_ALWAYS,0);
    textured_quad();sample(report,350,360,255,0,0);sample(report,650,360,0,255,0);sample(report,350,180,0,0,255);sample(report,650,180,255,255,255);
    /* Retiring and changing the source must not keep a cached old image. */
    pc_tex_mem_freed_hook(image,sizeof image);
    for(unsigned i=0;i<16;++i){image[i*2+1]=255;image[32+i*2]=255;image[33+i*2]=0;}
    GXInitTexObj(&object,image,4,4,GX_TF_RGBA8,GX_CLAMP,GX_CLAMP,0);GXLoadTexObj(&object,0);textured_quad();sample(report,480,272,255,255,0);
    glBindFramebuffer(GL_FRAMEBUFFER,0);render_shutdown();++checks;
    if(smbita_gx_texture_bytes()){++failures;fprintf(report,"GX texture ownership leak after shutdown\n");}
    fprintf(report,"GX reinit check starting with same source image address/content\n");fflush(report);
    if(!render_init("vita",960,544,false,0))return 1;
    glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);glReadBuffer(GL_COLOR_ATTACHMENT0);
    render_resize(960,544);g_something_with_GXSetProjectionv(projection,1);GXLoadPosMtxImm(model,0);GXSetCurrentMtx(0);
    GXSetViewport(0,0,640,480,0,1);GXSetCullMode(GX_CULL_NONE);GXSetZMode(0,GX_ALWAYS,0);
    GXTexObj after_restart={0};GXInitTexObj(&after_restart,image,4,4,GX_TF_RGBA8,GX_CLAMP,GX_CLAMP,0);
    GXLoadTexObj(&after_restart,0);textured_quad();sample(report,480,272,255,255,0);
    glBindFramebuffer(GL_FRAMEBUFFER,0);glDeleteFramebuffers(1,&framebuffer);glDeleteTextures(1,&target);
    render_shutdown();++checks;if(smbita_gx_texture_bytes()){++failures;fprintf(report,"GX texture ownership leak after reinit shutdown\n");}
    fprintf(report,"GX backend core fixtures %s: %u checks,%u failures,%u draws,%u API errors; not game compatibility/performance\n",failures?"FAILED":"passed",checks,failures,smbita_gx_draw_count(),smbita_gx_errors());
    return failures || smbita_gx_errors();
}
