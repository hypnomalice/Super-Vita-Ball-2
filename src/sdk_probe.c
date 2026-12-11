/* Diagnostic-only fixtures for real upstream SDK services. This file is not
 * a provider of renderer/game functionality in the eventual game executable. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "gc_memory.h"

extern uint32_t OSInitAlloc(uint32_t,uint32_t,int);
extern int OSCreateHeap(uint32_t,uint32_t);
extern void OSDestroyHeap(int);
extern int OSSetCurrentHeap(int);
extern void *OSAlloc(uint32_t);
extern void OSFree(void *);
extern uint32_t OSCheckHeap(int);
extern void *OSAllocFromHeap(int,uint32_t);
typedef struct {int32_t chan,fileNo,offset,length;uint16_t iBlock;} ProbeCardFile;
_Static_assert(sizeof(ProbeCardFile)==20,"CARDFileInfo ABI");
typedef void (*ProbeCallback)(int32_t,int32_t);
extern int32_t CARDMountAsync(int32_t,void *,ProbeCallback,ProbeCallback);
extern int32_t CARDUnmount(int32_t);
extern int32_t CARDOpen(int32_t,const char *,ProbeCardFile *);
extern int32_t CARDClose(ProbeCardFile *);
extern int32_t CARDCreateAsync(int32_t,const char *,uint32_t,ProbeCardFile *,ProbeCallback);
extern int32_t CARDWriteAsync(ProbeCardFile *,const void *,int32_t,int32_t,ProbeCallback);
extern int32_t CARDReadAsync(ProbeCardFile *,void *,int32_t,int32_t,ProbeCallback);
extern int32_t CARDDeleteAsync(int32_t,const char *,ProbeCallback);
extern int32_t CARDFreeBlocks(int32_t,int32_t *,int32_t *);
static unsigned invalidations,callbacks;
static int callback_result;
static void freed(const void *p,uint32_t bytes){if(p && bytes)++invalidations;}
/* Real GX core supplies this hook in the game. In this diagnostic the observer
 * verifies that the allocator invalidates ranges without pulling in a GPU. */
#ifdef SMBITA_PROBE_BACKEND
extern void (*pc_tex_mem_freed_hook)(const void *,uint32_t);
#else
void (*pc_tex_mem_freed_hook)(const void *,uint32_t)=freed;
#endif
static void completed(int32_t channel,int32_t result){
    if(channel==0)++callbacks;callback_result=result;
}

static int sdk_checks(FILE *report)
{
    unsigned checks=0;
#define CHECK(x) do{++checks;if(!(x)){fprintf(report,"SDK check FAILED line %d: %s\n",__LINE__,#x);return 1;}}while(0)
    uint32_t lo=gc_arena_lo_initial(),hi=gc_arena_hi_initial();
    CHECK(OSInitAlloc(lo,hi,16)==lo);
    int heap=OSCreateHeap(lo,hi);CHECK(heap>=0);
    uint32_t capacity=OSCheckHeap(heap);CHECK(capacity>16000000);
    OSSetCurrentHeap(heap);
    unsigned char *first=OSAlloc(79),*second=OSAlloc(1024);
    CHECK(first && second && !((uintptr_t)first&31) && !((uintptr_t)second&31));
    memset(first,0x53,79);memset(second,0x76,1024);
    CHECK(first[78]==0x53 && second[1023]==0x76);
    unsigned prior=invalidations;
    OSFree(first);OSFree(second);
    CHECK(invalidations==prior+2 && OSCheckHeap(heap)==capacity);
    first=OSAlloc(capacity);CHECK(first!=NULL);OSFree(first);
    CHECK(OSAllocFromHeap(-1,32)==NULL);
    prior=invalidations;OSDestroyHeap(heap);CHECK(invalidations==prior);
    heap=OSCreateHeap(lo,hi);CHECK(heap>=0 && invalidations==prior+1);OSDestroyHeap(heap);
    fprintf(report,"native SDK heap checks passed: %u checks\n",checks);

    ProbeCardFile file;
    callbacks=0;callback_result=999;
    CHECK(CARDMountAsync(0,NULL,NULL,completed)==0);
    CHECK(callbacks==1 && callback_result==0);
    int32_t free_bytes,free_files;
    CHECK(CARDFreeBlocks(0,&free_bytes,&free_files)==0);
    /* Never replace user data: a collision fails the diagnostic. */
    const char *name="__smbita_selftest__.dat";
    CHECK(CARDOpen(0,name,&file)==-4);
    CHECK(CARDCreateAsync(0,name,8192,&file,completed)==0);
    unsigned char source[8192],readback[8192];
    for(unsigned i=0;i<sizeof source;++i)source[i]=(unsigned char)(i*37+11);
    CHECK(CARDWriteAsync(&file,source,sizeof source,0,completed)==0 && callback_result==0);
    memset(readback,0,sizeof readback);
    CHECK(CARDReadAsync(&file,readback,sizeof readback,0,completed)==0 && !memcmp(source,readback,sizeof source));
    CHECK(CARDClose(&file)==0);
    CHECK(CARDUnmount(0)==0 && CARDMountAsync(0,NULL,NULL,completed)==0);
    CHECK(CARDOpen(0,name,&file)==0);
    memset(readback,0,sizeof readback);
    CHECK(CARDReadAsync(&file,readback,sizeof readback,0,completed)==0 && !memcmp(source,readback,sizeof source));
    CHECK(CARDReadAsync(&file,readback,512,8192,completed)<0);
    CHECK(CARDClose(&file)==0);
    CHECK(CARDDeleteAsync(0,name,completed)==0);
    int32_t after_bytes,after_files;
    CHECK(CARDFreeBlocks(0,&after_bytes,&after_files)==0 && after_bytes==free_bytes && after_files==free_files);
    CHECK(CARDOpen(0,name,&file)==-4);
    CHECK(CARDUnmount(0)==0);
    fprintf(report,"native SDK heap/card checks passed: %u checks; isolated selftest file removed\n",checks);
    return 0;
#undef CHECK
}
int smbita_sdk_probe(FILE *report){
    void (*previous)(const void *,uint32_t)=pc_tex_mem_freed_hook;
    pc_tex_mem_freed_hook=freed;
    int result=sdk_checks(report);pc_tex_mem_freed_hook=previous;return result;
}
