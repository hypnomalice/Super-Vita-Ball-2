#include "render.h"
#include "gx_gpu.h"
#include "gx_vitagl.h"
#include "iso.h"
#include "vita_config.h"
#include "stage_asset.h"
#include "gc_memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
extern void g_something_with_GXSetProjectionv(const Mtx44,int);
static void *read_asset(FILE *report,ISOArchive *iso,const char *name,size_t *size){
    int index=iso_path_to_index(iso,name);if(index<0)return NULL;*size=iso_entry_size(iso,index);
    if(!*size || *size>16*1024*1024)return NULL;
    void *p=malloc(*size);if(!p)return NULL;
    if(iso_file_read_at(iso,index,0,(uint32_t)*size,p)){free(p);return NULL;}
    fprintf(report,"read original %s FST=%d bytes=%u\n",name,index,(unsigned)*size);return p;
}
int smbita_stage_probe(FILE *report,const char *disc_path){
    int result=1,ready=0;void *gma=NULL,*tpl=NULL;ISOArchive *iso=iso_open(disc_path);if(!iso)return 1;
    size_t ng=0,nt=0;gma=read_asset(report,iso,"stage/st001.gma",&ng);tpl=read_asset(report,iso,"stage/st001.tpl",&nt);iso_close(iso);
    if(!gma || !tpl)goto done;
    /* Reserve the resident game arena before VitaGL sizes its free-memory
     * pools; late 24 MiB allocations cannot rely on those pools shrinking. */
    gc_mem_init();
    smbita_gx_set_report(report);if(!render_init("vita",960,544,true,0))goto done;ready=1;render_resize(960,544);
    float center[3],radius;if(smbita_stage_asset_open(report,gma,ng,tpl,nt,center,&radius))goto done;
    Vec eye={center[0]+radius*1.65f,center[1]+radius*1.4f,center[2]+radius*2.2f};
    Vec target={center[0],center[1],center[2]},up={0,1,0};Mtx view;Mtx44 projection={0};
    C_MTXLookAt(view,&eye,&up,&target);C_MTXPerspective(projection,45,4.0f/3.0f,fmaxf(radius*0.01f,0.1f),radius*20);
    g_something_with_GXSetProjectionv(projection,0);GXSetViewport(0,0,640,480,0,1);GXSetScissor(0,0,640,480);GXSetZMode(1,GX_LEQUAL,1);
    render_begin_frame();gx_gpu_gl.clear(NULL,0x203048FF,1,1);
    unsigned models=smbita_stage_asset_draw(&view[0][0]);render_end_frame();
    unsigned char *rgb=NULL;int w=0,h=0;
    if(!render_read_frame(&rgb,&w,&h) || w!=960 || h!=544)goto done;
    FILE *image=fopen(SMBITA_DATA_DIR "/st001.ppm","wb");if(!image)goto done;
    fprintf(image,"P6\n%d %d\n255\n",w,h);size_t pixels=(size_t)w*h;
    int wrote=fwrite(rgb,3,pixels,image)==pixels;fclose(image);if(!wrote)goto done;
    unsigned changed=0;for(size_t i=0;i<pixels;++i)if(abs(rgb[i*3]-32)>3 || abs(rgb[i*3+1]-48)>3 || abs(rgb[i*3+2]-72)>3)++changed;
    fprintf(report,"st001 capture: %dx%d models=%u draws=%u changed_pixels=%u texture_bytes=%llu API_errors=%u\n",w,h,models,smbita_gx_draw_count(),changed,(unsigned long long)smbita_gx_texture_bytes(),smbita_gx_errors());
    render_present();result=changed<1000 || smbita_gx_errors();
    fprintf(report,"st001 real model render %s; image=st001.ppm; visual inspection required; not full gameplay/performance\n",result?"FAILED":"passed");
done:
    if(ready)render_shutdown();smbita_stage_asset_close();free(gma);free(tpl);return result;
}
