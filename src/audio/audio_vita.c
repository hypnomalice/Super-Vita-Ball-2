#include "audio.h"
#include "audio_dsp.h"
#include "audio_mixer.h"
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <math.h>

static SceUID wake=-1,worker=-1,output=-1;
static int port=-1,initialized,worker_started,output_started;
static atomic_int quit;
enum { AUDIO_OUTPUT_FRAMES = 256 };
extern int smbita_load_prof_enabled __attribute__((weak));
/* The output thread sends one sample per device block to the frame profiler.
 * The two cursors keep profiling independent of device timing and SD writes. */
enum { AUDIO_QUEUE_PROFILE_BLOCKS = 4096 };
static uint32_t queue_profile[AUDIO_QUEUE_PROFILE_BLOCKS];
static atomic_uint queue_profile_read, queue_profile_write;
static bool profile_queue;

static void profile_queue_sample(uint32_t frames)
{
    unsigned write = atomic_load_explicit(&queue_profile_write, memory_order_relaxed);
    unsigned read = atomic_load_explicit(&queue_profile_read, memory_order_acquire);
    if (write - read == AUDIO_QUEUE_PROFILE_BLOCKS) return;
    queue_profile[write % AUDIO_QUEUE_PROFILE_BLOCKS] = frames;
    atomic_store_explicit(&queue_profile_write, write + 1, memory_order_release);
}

SmbitaAudioQueueStats smbita_audio_queue_profile(void)
{
    unsigned read = atomic_load_explicit(&queue_profile_read, memory_order_relaxed);
    unsigned write = atomic_load_explicit(&queue_profile_write, memory_order_acquire);
    SmbitaAudioQueueStats stats = {.count = write - read, .min = UINT32_MAX};
    for (; read != write; ++read) {
        uint32_t frames = queue_profile[read % AUDIO_QUEUE_PROFILE_BLOCKS];
        if (frames < stats.min) stats.min = frames;
        if (frames > stats.max) stats.max = frames;
        stats.sum += frames;
    }
    atomic_store_explicit(&queue_profile_read, read, memory_order_release);
    return stats;
}

static void notify(void){if(wake>=0)sceKernelSignalSema(wake,1);}
static int mix_thread(SceSize argc,void *argv){
    (void)argc;(void)argv;
    while(!atomic_load(&quit)){
        unsigned timeout=50000;sceKernelWaitSema(wake,1,&timeout);
        smbita_dsp_process();
    }
    smbita_dsp_process();return 0;
}
static int out_thread(SceSize argc,void *argv){
    (void)argc;(void)argv;
    float mix[AUDIO_OUTPUT_FRAMES * 2];
    /* Keep the submitted buffer intact while the device consumes it. */
    _Alignas(64) int16_t buffers[2][AUDIO_OUTPUT_FRAMES * 2];
    unsigned next_buffer = 0;
    while(!atomic_load(&quit)){
        int16_t *pcm = buffers[next_buffer];
        uint32_t queued = smbita_dsp_read(mix,AUDIO_OUTPUT_FRAMES);
        if (profile_queue) profile_queue_sample(queued);
        for(unsigned i=0;i<AUDIO_OUTPUT_FRAMES*2;++i){
            float value=isfinite(mix[i])?mix[i]:0;
            value=value>1?1:value< -1?-1:value;
            pcm[i]=(int16_t)lrintf(value*32767);
        }
        if(sceAudioOutOutput(port,pcm)<0)break;
        next_buffer ^= 1u;
    }
    sceAudioOutOutput(port,NULL);
    return 0;
}
bool audio_init(void){
    if(initialized)return true;
    profile_queue = &smbita_load_prof_enabled && smbita_load_prof_enabled;
    atomic_store(&queue_profile_read, 0);
    atomic_store(&queue_profile_write, 0);
    atomic_store(&quit,0);
    wake=sceKernelCreateSema("SMBITA DSP wake",0,0,65535,NULL);
    if(wake<0)return false;
    if(!smbita_dsp_init(notify)){sceKernelDeleteSema(wake);wake=-1;return false;}
    initialized=1;
    port=sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN,AUDIO_OUTPUT_FRAMES,ADSP_RATE,SCE_AUDIO_OUT_MODE_STEREO);
    if(port<0){audio_shutdown();return false;}
    worker=sceKernelCreateThread("SMBITA DSP",mix_thread,0x60,65536,0,0x40000,NULL);
    output=sceKernelCreateThread("SMBITA audio",out_thread,0x50,32768,0,0x40000,NULL);
    if(worker<0 || output<0){audio_shutdown();return false;}
    if(sceKernelStartThread(worker,0,NULL)<0){audio_shutdown();return false;}
    worker_started=1;
    if(sceKernelStartThread(output,0,NULL)<0){audio_shutdown();return false;}
    output_started=1;
    return true;
}
void audio_shutdown(void){
    if(!initialized)return;
    adsp_flush();atomic_store(&quit,1);notify();
    if(output>=0){if(output_started)sceKernelWaitThreadEnd(output,NULL,NULL);sceKernelDeleteThread(output);output=-1;output_started=0;}
    if(worker>=0){if(worker_started)sceKernelWaitThreadEnd(worker,NULL,NULL);sceKernelDeleteThread(worker);worker=-1;worker_started=0;}
    if(port>=0){sceAudioOutReleasePort(port);port=-1;}
    smbita_dsp_shutdown();
    if(wake>=0){sceKernelDeleteSema(wake);wake=-1;}initialized=0;
}
void audio_update(void){}
void audio_set_master_volume(float v){adsp_set_master(v<0?0:v>1?1:v);}
/* Group Music/SFX gains remain owned by the game's MusyX synth, not duplicated
 * as a second master gain at this device boundary. */
void audio_set_music_volume(float v){(void)v;}
void audio_set_sfx_volume(float v){(void)v;}
int audio_get_device_count(void){return initialized && port>=0;}
const AudioDeviceInfo *audio_get_device_info(int index){
    static const AudioDeviceInfo info={0,"Vita stereo 48 kHz",true};
    return index==0 && audio_get_device_count()?&info:NULL;
}
bool audio_set_output_device(int id){return id==0 && audio_get_device_count();}
