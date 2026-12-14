#include "vita_render_jobs.h"
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static SmbitaPlacement placements[SMBITA_RENDER_PLACEMENTS];
typedef struct { float matrix[3][4]; int visible; } PlacementDraw;
static PlacementDraw draws[SMBITA_RENDER_PLACEMENTS];
static float camera[3][4], planes[4][3];
static unsigned count, sequence;
static atomic_uint published, completed;
static atomic_bool busy, quit;
static SceUID worker=-1, wake=-1;
unsigned smbita_render_job_hits;

static void prepare(unsigned index) {
    const SmbitaPlacement *p=placements+index;
    PlacementDraw *draw=draws+index;
    float point[3];
    for (unsigned row=0; row<3; ++row) {
        const float *a=camera[row];
        float *m=draw->matrix[row];
        for (unsigned col=0; col<4; ++col)
            m[col]=a[0]*p->local[0][col]+a[1]*p->local[1][col]+a[2]*p->local[2][col];
        m[3]+=a[3];
        point[row]=m[0]*p->center[0]+m[1]*p->center[1]+m[2]*p->center[2]+m[3];
    }
    draw->visible=!(point[2]>p->radius);
    for (unsigned i=0; draw->visible && i<4; ++i)
        if (point[0]*planes[i][0]+point[1]*planes[i][1]+point[2]*planes[i][2] < -p->radius)
            draw->visible=0;
}

static int run(SceSize size, void *arg) {
    (void)size; (void)arg;
    while (sceKernelWaitSema(wake,1,NULL)>=0) {
        if (atomic_load(&quit)) break;
        if (!atomic_load_explicit(&published,memory_order_acquire)) continue;
        for (unsigned i=0; i<count; ++i) {
            if (placements[i].serial) prepare(i);
            if ((i & 7u)==7u) atomic_store_explicit(&completed,i+1,memory_order_release);
        }
        atomic_store_explicit(&completed,count,memory_order_release);
        atomic_store_explicit(&busy,0,memory_order_release);
    }
    return 0;
}

SmbitaPlacement *smbita_render_jobs_begin(unsigned n) {
    if (worker<0) {
        wake=sceKernelCreateSema("SMBITA render work",0,0,1,NULL);
        if (wake<0) return NULL;
        worker=sceKernelCreateThread("SMBITA world prepare",run,0x78,16384,0,0,NULL);
        if (worker<0 || sceKernelStartThread(worker,0,NULL)<0) {
            if (worker>=0) sceKernelDeleteThread(worker);
            sceKernelDeleteSema(wake);
            worker=wake=-1;
            return NULL;
        }
    }
    if (!n || n>SMBITA_RENDER_PLACEMENTS || atomic_load_explicit(&busy,memory_order_acquire))
        return NULL;
    atomic_store(&published,0);
    atomic_store(&completed,0);
    count=n;
    return placements;
}

unsigned smbita_render_jobs_publish(const void *view, const void *normals) {
    memcpy(camera,view,sizeof camera);
    memcpy(planes,normals,sizeof planes);
    if (++sequence==0) ++sequence;
    atomic_store(&busy,1);
    atomic_store_explicit(&published,sequence,memory_order_release);
    sceKernelSignalSema(wake,1);
    return sequence;
}

int smbita_render_jobs_get(unsigned ticket,unsigned index,unsigned serial,const void *view,
                          const void *normals,const void *center,float radius,void *matrix,int *visible) {
    if (!ticket || !serial || ticket!=atomic_load(&published) ||
        index>=atomic_load_explicit(&completed,memory_order_acquire)) return 0;
    const SmbitaPlacement *p=placements+index;
    if (serial!=p->serial || memcmp(view,camera,sizeof camera) ||
        memcmp(normals,planes,sizeof planes) || memcmp(center,p->center,sizeof p->center) ||
        memcmp(&radius,&p->radius,sizeof radius)) return 0;
    memcpy(matrix,draws[index].matrix,sizeof draws[index].matrix);
    *visible=draws[index].visible;
    ++smbita_render_job_hits;
    return 1;
}

void smbita_render_jobs_stop(void) {
    if (worker<0) return;
    atomic_store(&quit,1);
    sceKernelSignalSema(wake,1);
    sceKernelWaitThreadEnd(worker,NULL,NULL);
    sceKernelDeleteThread(worker);
    sceKernelDeleteSema(wake);
    worker=wake=-1;
    atomic_store(&quit,0);
    atomic_store(&busy,0);
    atomic_store(&published,0);
}

static struct {
    SceUID thread, wake, done;
    void (*decode)(void *);
    void *input;
    atomic_bool quit, ready, complete;
} wave = {.thread = -1, .wake = -1, .done = -1};
unsigned smbita_wave_vertices, smbita_wave_candidates, smbita_wave_max_strip;

static int wave_run(SceSize size, void *arg) {
    (void)size; (void)arg;
    while (sceKernelWaitSema(wave.wake, 1, NULL) >= 0) {
        if (atomic_load_explicit(&wave.quit, memory_order_acquire)) break;
        if (!atomic_load_explicit(&wave.ready, memory_order_acquire)) abort();
        wave.decode(wave.input);
        atomic_store_explicit(&wave.complete, 1, memory_order_release);
        if (sceKernelSignalSema(wave.done, 1) < 0) abort();
    }
    return 0;
}

static void wave_delete_semaphores(void) {
    if (wave.wake >= 0) sceKernelDeleteSema(wave.wake);
    if (wave.done >= 0) sceKernelDeleteSema(wave.done);
    wave.wake = wave.done = -1;
}

int smbita_wave_jobs_begin(void (*decode)(void *), void *input) {
    if (wave.thread < 0) {
        wave.wake = sceKernelCreateSema("SMBITA wave work", 0, 0, 1, NULL);
        wave.done = sceKernelCreateSema("SMBITA wave done", 0, 0, 1, NULL);
        if (wave.wake < 0 || wave.done < 0) {
            wave_delete_semaphores();
            return 0;
        }
        atomic_store(&wave.quit, 0);
        wave.thread = sceKernelCreateThread("SMBITA wave vertices", wave_run, 0x78, 16384, 0, 0x40000, NULL);
        if (wave.thread < 0 || sceKernelStartThread(wave.thread, 0, NULL) < 0) {
            if (wave.thread >= 0) sceKernelDeleteThread(wave.thread);
            wave.thread = -1;
            wave_delete_semaphores();
            return 0;
        }
    }
    wave.decode = decode;
    wave.input = input;
    atomic_store_explicit(&wave.complete, 0, memory_order_relaxed);
    atomic_store_explicit(&wave.ready, 1, memory_order_release);
    return sceKernelSignalSema(wave.wake, 1) >= 0;
}

void smbita_wave_jobs_wait(void) {
    if (sceKernelWaitSema(wave.done, 1, NULL) < 0) abort();
    if (!atomic_load_explicit(&wave.complete, memory_order_acquire)) abort();
    atomic_store_explicit(&wave.ready, 0, memory_order_relaxed);
}

int smbita_wave_jobs_ready(void) {
    return atomic_load_explicit(&wave.complete, memory_order_acquire);
}

void smbita_wave_jobs_stop(void) {
    if (wave.thread < 0) return;
    atomic_store_explicit(&wave.quit, 1, memory_order_release);
    sceKernelSignalSema(wave.wake, 1);
    sceKernelWaitThreadEnd(wave.thread, NULL, NULL);
    sceKernelDeleteThread(wave.thread);
    wave.thread = -1;
    wave_delete_semaphores();
}
