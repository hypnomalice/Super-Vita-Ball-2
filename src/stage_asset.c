/* Model-preview context only. Real endian/material/display-list code is in
 * upstream TUs; this file supplies a genuine isolated SDK heap, not game boot. */
#include "avdisp.h"
#include "gc_memory.h"
#include "stage_asset.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

extern void g_init_gma(void *,u8 *,void *);
extern void pc_swap_tpl(void *);
extern void g_avdisp_draw_model_now1(struct GMAModel *);
extern u32 OSInitAlloc(u32,u32,int);
extern int OSCreateHeap(u32,u32);
extern void OSDestroyHeap(int);
extern void *OSAllocFromHeap(int,u32);
static struct GMA archive;
static struct TPL textures;
struct GMA *stage_gma=&archive,*g_bg_gma;
extern int currentHeap;
static int owns_heap;
static FILE *asset_report;
static unsigned drawable;
_Static_assert(sizeof(struct GMA)==16 && sizeof(struct TPL)==16,"retail archive ABI");

/* Required by actual avdisp material creation; allocated by original OS shim. */
void *alloc_from_heap_or_panic(int heap,u32 bytes,char *file,int line){
    void *p=OSAllocFromHeap(heap,bytes);
    if(!p){fprintf(asset_report,"stage material allocation failed %u at %s:%d\n",bytes,file,line);fflush(asset_report);abort();}
    memset(p,0,bytes);return p;
}
static u32 be32(const u8 *p){return (u32)p[0]<<24|(u32)p[1]<<16|(u32)p[2]<<8|p[3];}
static u16 be16(const u8 *p){return (u16)((u16)p[0]<<8|p[1]);}
static int span(size_t start,size_t size,size_t limit){return start<=limit && size<=limit-start;}
static int validate_tpl(const u8 *p,size_t n){
    if(n<4)return 0;u32 count=be32(p);if(!count || count>4096 || !span(4,(size_t)count*16,n))return 0;
    for(u32 i=0;i<count;++i){const u8 *t=p+4+i*16;u32 raw_fmt=be32(t),fmt=raw_fmt&31,off=be32(t+4);u32 w=be16(t+8),h=be16(t+10);
        /* Retail TPLs contain noninitializable 0x100 descriptor slots. The
         * original avdisp initializer handles these without reading texels. */
        if(raw_fmt&0x100)continue;
        if(!w || !h || w>4096 || h>4096)return 0;
        unsigned tw=4,th=4,bytes=32;
        switch(fmt){case 0:case 8:case 14:tw=8;th=8;break;case 1:case 2:case 9:tw=8;break;case 3:case 4:case 5:case 10:break;case 6:bytes=64;break;default:return 0;}
        size_t payload=(size_t)((w+tw-1)/tw)*((h+th-1)/th)*bytes;
        if(!span(off,payload,n))return 0;
    }return 1;
}
static int validate_gma(const u8 *p,size_t n){
    if(n<8)return 0;u32 count=be32(p),base=be32(p+4);size_t names=8+(size_t)count*8;
    if(!count || count>512 || names>base || base>n)return 0;
    for(u32 i=0;i<count;++i){u32 off=be32(p+8+i*8),name=be32(p+12+i*8);if(off==UINT32_MAX)continue;
        if(name>=base-names || !memchr(p+names+name,0,base-names-name))return 0;
        size_t start=(size_t)base+off,end=n;if(!span(start,0x40,n))return 0;
        for(u32 j=0;j<count;++j){u32 next=be32(p+8+j*8);if(next!=UINT32_MAX && next>off && (size_t)base+next<end)end=(size_t)base+next;}
        const u8 *m=p+start;u32 flags=be32(m+4),header=be32(m+0x20);u32 layers=be16(m+0x18),shapes=be16(m+0x1a)+be16(m+0x1c);
        if(memcmp(m,"GCMF",4) || (flags&0x18) || !span(start,header,end) || header<0x40+(size_t)layers*0x20)return 0;
        if((flags&4) && 0x40+(size_t)layers*32+(size_t)m[0x1e]*48>header)return 0;
        size_t at=start+header;
        for(u32 j=0;j<shapes;++j){if(!span(at,0x60,end))return 0;const u8 *s=p+at;unsigned d=s[0x13];
            at+=0x60;if(d&1){u32 len=be32(s+0x28);if(!span(at,len,end))return 0;at+=len;}
            if(d&2){u32 len=be32(s+0x2c);if(!span(at,len,end))return 0;at+=len;}
            if(d&12){if(!span(at,32,end))return 0;size_t len=(size_t)be32(p+at+8)+be32(p+at+12)+32;if(!span(at,len,end))return 0;at+=len;}
        }
    }return 1;
}
int smbita_stage_asset_open(FILE *report,void *gma,size_t gma_size,void *tpl,size_t tpl_size,float center[3],float *radius){
    asset_report=report;drawable=0;
    if(!validate_gma(gma,gma_size) || !validate_tpl(tpl,tpl_size)){fprintf(report,"st001 archive bounds/format validation FAILED\n");return 1;}
    gc_mem_init();u32 lo=gc_arena_lo_initial(),hi=gc_arena_hi_initial();lo=OSInitAlloc(lo,hi,8);currentHeap=OSCreateHeap(lo,hi);
    if(currentHeap<0)return 1;owns_heap=1;
    pc_swap_tpl(tpl);textures.numTextures=*(u32 *)tpl;textures.texHeaders=(void *)((u8 *)tpl+4);textures.fileData=tpl;textures.texObjs=0;
    g_init_gma(&archive,gma,&textures);
    float lower[3]={1e30f,1e30f,1e30f},upper[3]={-1e30f,-1e30f,-1e30f};
    for(u32 i=0;i<archive.numModels;++i){struct GMAModel *m=archive.modelEntries[i].model;const char *name=archive.modelEntries[i].name;
        if(!m || strstr(name,"NODISP"))continue;
        float *c=&m->boundSphereCenter.x,r=m->boundSphereRadius;
        fprintf(report,"st001 model %u %s flags=%x shapes=%u+%u layers=%u sphere=(%.3f,%.3f,%.3f;%.3f)\n",i,name,(unsigned)m->flags,m->opaqueShapeCount,m->translucentShapeCount,m->tevLayerCount,c[0],c[1],c[2],r);
        if(!isfinite(r) || r<=0)return 1;
        for(unsigned k=0;k<3;++k){if(!isfinite(c[k]))return 1;lower[k]=fminf(lower[k],c[k]-r);upper[k]=fmaxf(upper[k],c[k]+r);}++drawable;
    }
    if(!drawable)return 1;
    *radius=0;for(unsigned k=0;k<3;++k){center[k]=(lower[k]+upper[k])*0.5f;*radius=fmaxf(*radius,(upper[k]-lower[k])*0.5f);}
    fprintf(report,"st001 real archives initialized: %u models,%u textures,%u drawable; no game startup\n",archive.numModels,textures.numTextures,drawable);fflush(report);return 0;
}
unsigned smbita_stage_asset_draw(const float *view){
    load_gx_pos_nrm_mtx((float (*)[4])view,0);
    for(u32 i=0;i<archive.numModels;++i){struct GMAModel *m=archive.modelEntries[i].model;
        if(m && !strstr(archive.modelEntries[i].name,"NODISP"))g_avdisp_draw_model_now1(m);
    }return drawable;
}
void smbita_stage_asset_close(void){if(owns_heap){OSDestroyHeap(currentHeap);currentHeap=-1;owns_heap=0;}smbita_gc_mem_shutdown();memset(&archive,0,sizeof archive);memset(&textures,0,sizeof textures);}
