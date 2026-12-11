#include "audio.h"
#include "audio_dsp.h"
#include "audio_mixer.h"
#include "platform.h"
#include <stdio.h>
int smbita_audio_device_probe(FILE *report){
    static const int16_t quiet[4]={0,0,0,0};
    if(!audio_init()){fprintf(report,"native audio device startup FAILED\n");return 1;}
    if(audio_get_device_count()!=1 || !audio_get_device_info(0)){audio_shutdown();return 1;}
    adsp_voice_start(0,quiet,4,0,4,adsp_step_for_rate(48000),.5f,.5f);
    for(unsigned i=0;i<22;++i)adsp_tick();adsp_flush();
    platform_sleep_ms(150);audio_shutdown();
    uint64_t frames=smbita_dsp_rendered_frames();
    if(frames!=5280 || audio_get_device_count()!=0){fprintf(report,"native audio worker drain FAILED %llu\n",(unsigned long long)frames);return 1;}
    /* Repeated startup/close exercises semaphore/thread/port ownership. */
    if(!audio_init())return 1;audio_shutdown();audio_shutdown();
    fprintf(report,"native audio device/worker lifecycle passed: stereo48000,5280 silent frames; listening unverified\n");
    return 0;
}
