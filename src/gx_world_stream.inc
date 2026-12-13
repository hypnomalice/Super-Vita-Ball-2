/* Only the game thread publishes records into the live geometry owners.
 * The file worker receives names and keys. It never reads game pointers. */
typedef struct {
    char path[80];
    unsigned key, serial;
    int pending, finished;
    WorldGeometry result;
} WorldRead;

static WorldRead stream_reads[2]; /* 0 = stage, 1 = backdrop */
#include <stdatomic.h>
static SceUID stream_mutex=-1, stream_wake=-1, stream_thread=-1, stream_budget=-1;
static atomic_int wants_io;
static unsigned backdrop_key;
static int stream_quit;
extern struct GMA *g_bg_gma;

/* One optional 64 KiB body read per visible READY or PLAY frame. The
 * original stage assets get the disk during the initial loading transition. */
void smbita_world_stream_frame(int playable) {
    if (playable && stream_budget>=0 && atomic_load(&wants_io))
        sceKernelSignalSema(stream_budget,1);
}

static int world_read_permit(int slot,unsigned serial) {
    atomic_store(&wants_io,1);
    if (sceKernelWaitSema(stream_budget,1,NULL)<0) return 0;
    atomic_store(&wants_io,0);
    sceKernelLockMutex(stream_mutex,1,NULL);
    int ok=!stream_quit && stream_reads[slot].serial==serial;
    sceKernelUnlockMutex(stream_mutex,1);
    return ok;
}

static int world_read_body(FILE *file,unsigned char *body,size_t size,int slot,unsigned serial) {
    if (slot<0) return fread(body,1,size,file)==size;
    while (size) {
        size_t bytes=size>65536u ? 65536u : size;
        if (!world_read_permit(slot,serial) || fread(body,1,bytes,file)!=bytes) return 0;
        body+=bytes;
        size-=bytes;
    }
    return 1;
}

static int world_read_worker(SceSize size, void *arg) {
    (void)size; (void)arg;
    while (sceKernelWaitSema(stream_wake,1,NULL)>=0) {
        for (;;) {
            sceKernelLockMutex(stream_mutex,1,NULL);
            if (stream_quit) {
                sceKernelUnlockMutex(stream_mutex,1);
                return 0;
            }
            int slot=-1;
            if (stream_reads[0].pending) slot=0;
            else if (stream_reads[1].pending) slot=1;
            if (slot<0) {
                sceKernelUnlockMutex(stream_mutex,1);
                break;
            }
            WorldRead *r=&stream_reads[slot];
            char path[sizeof r->path];
            memcpy(path,r->path,sizeof path);
            unsigned key=r->key, serial=r->serial;
            r->pending=0;
            sceKernelUnlockMutex(stream_mutex,1);

            WorldGeometry result={0};
            if (world_read_permit(slot,serial)) world_open(&result,path,key,slot,serial);
            sceKernelLockMutex(stream_mutex,1,NULL);
            if (r->serial==serial && !stream_quit) {
                r->result=result;
                result=(WorldGeometry){0};
                r->finished=1;
            }
            sceKernelUnlockMutex(stream_mutex,1);
            world_geometry_release(&result);
        }
    }
    return 0;
}

static int world_stream_start(void) {
    if (stream_thread>=0) return 1;
    stream_mutex=sceKernelCreateMutex("SMBITA geometry status",0,0,NULL);
    stream_wake=sceKernelCreateSema("SMBITA geometry request",0,0,1,NULL);
    stream_budget=sceKernelCreateSema("SMBITA geometry read budget",0,0,1,NULL);
    if (stream_mutex>=0 && stream_wake>=0 && stream_budget>=0)
        stream_thread=sceKernelCreateThread("SMBITA geometry IO",world_read_worker,0x82,32768,0,0,NULL);
    if (stream_thread>=0 && sceKernelStartThread(stream_thread,0,NULL)>=0) return 1;
    if (stream_thread>=0) sceKernelDeleteThread(stream_thread);
    if (stream_mutex>=0) sceKernelDeleteMutex(stream_mutex);
    if (stream_wake>=0) sceKernelDeleteSema(stream_wake);
    if (stream_budget>=0) sceKernelDeleteSema(stream_budget);
    stream_thread=stream_mutex=stream_wake=stream_budget=-1;
    return 0;
}

static void world_cancel(int slot) {
    if (stream_thread<0) return;
    sceKernelLockMutex(stream_mutex,1,NULL);
    WorldRead *r=&stream_reads[slot];
    WorldGeometry old=r->result;
    r->result=(WorldGeometry){0};
    ++r->serial;
    r->key=0;
    r->pending=0;
    r->finished=0;
    r->path[0]='\0';
    sceKernelUnlockMutex(stream_mutex,1);
    world_geometry_release(&old);
}

static void world_request(int slot,unsigned key,const char *path) {
    if (!world_stream_start()) return;
    sceKernelLockMutex(stream_mutex,1,NULL);
    WorldRead *r=&stream_reads[slot];
    int changed=r->key!=key || strcmp(r->path,path);
    WorldGeometry old={0};
    if (changed) {
        old=r->result;
        r->result=(WorldGeometry){0};
        ++r->serial;
        r->key=key;
        r->pending=1;
        r->finished=0;
        snprintf(r->path,sizeof r->path,"%s",path);
    }
    sceKernelUnlockMutex(stream_mutex,1);
    world_geometry_release(&old);
    if (changed) sceKernelSignalSema(stream_wake,1);
}

unsigned smbita_world_prefetch_background(const char *stem) {
    if (!world_scene_enabled() || !stem) return 0;
    size_t n=strlen(stem);
    if (!n || n>32 || strspn(stem,"abcdefghijklmnopqrstuvwxyz0123456789_")!=n) return 0;
    unsigned key=world_crc32((const unsigned char *)stem,n);
    if (backdrop_key!=key || !backdrop_geometry.models) {
        char path[80];
        snprintf(path,sizeof path,"ux0:data/SMBITA/%s.nwp",stem);
        world_request(1,key,path);
    }
    return key;
}

void smbita_world_stream_poll(void) {
    if (stream_thread<0) return;
    int want_stage=!stage_geometry.models && world_stage && stage_gma && current_stage_id==(int)world_stage;
    int want_bg=!backdrop_geometry.models && backdrop_owner && backdrop_owner==g_bg_gma;
    if (!want_stage && !want_bg) return;
    if (sceKernelTryLockMutex(stream_mutex,1)<0) return;
    int open_atlas=0;
    if (want_stage) {
        WorldRead *r=&stream_reads[0];
        if (r->finished && r->key==world_stage) {
            if (r->result.models && r->result.model_count==stage_gma->numModels) {
                stage_geometry=r->result;
                r->result=(WorldGeometry){0};
                ++world_geometry_revision;
                open_atlas=1;
            }
            r->finished=0;
            r->key=0;
        }
    }
    if (want_bg) {
        WorldRead *r=&stream_reads[1];
        if (r->finished && r->key==backdrop_key) {
            if (r->result.models && r->result.model_count==backdrop_owner->numModels) {
                backdrop_geometry=r->result;
                r->result=(WorldGeometry){0};
                ++world_geometry_revision;
            }
            r->finished=0;
            r->key=0;
        }
    }
    sceKernelUnlockMutex(stream_mutex,1);
    if (open_atlas) world_atlas_open();
}

static void world_stream_stop(void) {
    if (stream_thread<0) return;
    sceKernelLockMutex(stream_mutex,1,NULL);
    stream_quit=1;
    sceKernelUnlockMutex(stream_mutex,1);
    sceKernelSignalSema(stream_budget,1);
    sceKernelSignalSema(stream_wake,1);
    sceKernelWaitThreadEnd(stream_thread,NULL,NULL);
    sceKernelDeleteThread(stream_thread);
    sceKernelDeleteSema(stream_wake);
    sceKernelDeleteSema(stream_budget);
    sceKernelDeleteMutex(stream_mutex);
    for (int i=0;i<2;++i) {
        world_geometry_release(&stream_reads[i].result);
        stream_reads[i]=(WorldRead){0};
    }
    world_cache_reset();
    stream_thread=stream_wake=stream_mutex=stream_budget=-1;
    atomic_store(&wants_io,0);
    stream_quit=0;
}
