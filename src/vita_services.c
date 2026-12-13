#include "platform.h"
#include "iso.h"
#include "vita_config.h"
#include "vita_services.h"
#include "gc_memory.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/stat.h>
#endif
static ISOArchive *disc;
static const char *userdata=SMBITA_SAVE_DIR "/";
#ifdef __vita__
void smbita_setup_qa_saves(void)
{
    FILE *route = fopen(SMBITA_DATA_DIR "/local_qa.txt", "r");
    if (!route) return;
    fclose(route);
    FILE *flag = fopen(SMBITA_DATA_DIR "/qa_saves.txt", "r");
    if (!flag) return;
    const int enabled = fgetc(flag) == '1';
    fclose(flag);
    if (enabled) {
        static const char folder[] = SMBITA_DATA_DIR "/qa_story_saves";
        sceIoMkdir(folder, 0777);
        userdata = SMBITA_DATA_DIR "/qa_story_saves/";
    }
}
#else
void smbita_test_userdata_root(const char *path){userdata=path;}
#endif
const char *pc_userdata_base(void){return userdata;}
const char *platform_get_save_dir(void){return userdata;}
ISOArchive *platform_get_iso_archive(void){return disc;}
void *DVDGetCurrentDiskID(void){return gc_mem_ptr(UINT32_C(0x80000000));}
bool platform_load_iso(const char *path){
    ISOArchive *next=iso_open(path);
    if(!next)return false;
    const GCDiscHeader *h=iso_archive_header(next);
    if(!h || memcmp(h->game_code,"GM2E",4) || memcmp(h->maker_code,"8P",2) || h->disc_id || h->version){
        iso_close(next);return false;
    }
    if(disc)iso_close(disc);
    disc=next;return true;
}
bool platform_startup_iso(void){return platform_load_iso(SMBITA_DATA_DIR "/game.iso");}
void smbita_services_shutdown(void){if(disc)iso_close(disc);disc=NULL;}
uint64_t platform_get_time_ns(void){
#ifdef __vita__
    return sceKernelGetProcessTimeWide()*1000;
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000000+(unsigned long)t.tv_nsec;
#endif
}
uint64_t platform_get_ticks_ms(void){return platform_get_time_ns()/1000000;}
void platform_sleep_ms(uint32_t ms){
#ifdef __vita__
    while(ms>1000000){sceKernelDelayThread(1000000000);ms-=1000000;}
    if(ms)sceKernelDelayThread(ms*1000);
#else
    struct timespec delay={ms/1000,(long)(ms%1000)*1000000};
    while(nanosleep(&delay,&delay)!=0 && errno==EINTR){}
#endif
}
