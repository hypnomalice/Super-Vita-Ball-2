#include "audio_mixer.h"
#include "audio_dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static unsigned marker;
static void mark(void *payload){memcpy(&marker,payload,4);}
int smbita_audio_probe(FILE *report)
{
    unsigned checks=0;
#define CHECK(x) do{++checks;if(!(x)){fprintf(report,"DSP check FAILED line %d: %s\n",__LINE__,#x);smbita_dsp_shutdown();return 1;}}while(0)
    enum {
        probe_ticks = (SMBITA_DSP_PRIME_FRAMES + ADSP_TICK_FRAMES - 1) / ADSP_TICK_FRAMES,
        probe_frames = probe_ticks * ADSP_TICK_FRAMES,
    };
    const int16_t tone[4]={8192,8192,8192,8192};
    float output[probe_frames*2];
    CHECK(smbita_dsp_init(NULL));CHECK(!smbita_dsp_init(NULL));
    CHECK(smbita_dsp_adpcm_sample(7, 15, INT16_MAX, INT16_MAX, INT16_MAX, INT16_MAX) == INT16_MAX);
    CHECK(smbita_dsp_adpcm_sample(-8, 15, INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN) == INT16_MIN);
    adsp_voice_start(0,tone,4,0,4,adsp_step_for_rate(48000),.5f,.25f);
    for(unsigned i=0;i<probe_ticks;++i)adsp_tick();
    adsp_flush();smbita_dsp_process();
    CHECK(smbita_dsp_rendered_frames()==probe_frames);
    smbita_dsp_read(output,probe_frames);
    for(unsigned i=0;i<probe_frames;++i){
        CHECK(fabsf(output[i*2]-(i<240?0:.125f))<.000001f);
        CHECK(fabsf(output[i*2+1]-(i<240?0:.0625f))<.000001f);
    }
    adsp_voice_stop(0);for(unsigned i=0;i<probe_ticks;++i)adsp_tick();adsp_flush();smbita_dsp_process();
    smbita_dsp_read(output,probe_frames);
    for(unsigned i=480;i<probe_frames;++i)CHECK(output[i*2]==0 && output[i*2+1]==0);
    uint32_t value=0x534d4249;adsp_run(mark,&value,4);value=0;adsp_flush();smbita_dsp_process();
    CHECK(marker==0x534d4249); /* command payload is copied, not borrowed */
#ifdef SMBITA_AUDIO_LONG_TEST
    for(unsigned i=0;i<600000;++i){
        adsp_voice_set(0,adsp_step_for_rate(48000),0,0);
        if(!(i%4096)){adsp_flush();smbita_dsp_process();}
    }
    value=0x57524150;adsp_run(mark,&value,4);adsp_flush();smbita_dsp_process();
    CHECK(marker==value); /* more than one 16MB queue length, processed in order */
#endif
    /* Reinitialization must clear the original mixer's look-ahead/limiter. */
    adsp_voice_start(0,tone,4,0,4,adsp_step_for_rate(48000),100,100);
    adsp_tick();adsp_flush();smbita_dsp_process();smbita_dsp_shutdown();smbita_dsp_shutdown();
    CHECK(smbita_dsp_init(NULL));
    adsp_voice_start(0,tone,4,0,4,adsp_step_for_rate(48000),.5f,.25f);
    for(unsigned i=0;i<probe_ticks;++i)adsp_tick();adsp_flush();smbita_dsp_process();smbita_dsp_read(output,probe_frames);
    CHECK(fabsf(output[480]-.125f)<.000001f);
    smbita_dsp_shutdown();
    /* Zero predictor, shift 12, and repeated nibbles of either sign. */
    for (int sign = -1; sign <= 1; sign += 2) {
        CHECK(smbita_dsp_init(NULL));
        unsigned char *adpcm=malloc(ADSP_STREAM_BYTES);CHECK(adpcm!=NULL);
        memset(adpcm, sign < 0 ? 0xff : 0x11, ADSP_STREAM_BYTES);
        for(unsigned i=0;i<ADSP_STREAM_BYTES;i+=8)adpcm[i]=12;
        int16_t coefs[16]={0};
        adsp_stream_upload(0,0,adpcm,ADSP_STREAM_BYTES);free(adpcm);
        adsp_stream_start(0,coefs,adsp_step_for_rate(48000),.5f,.25f);
        for(unsigned i=0;i<probe_ticks;++i)adsp_tick();
        adsp_flush();smbita_dsp_process();smbita_dsp_read(output,probe_frames);
        for(unsigned i=480;i<probe_frames;++i){
            CHECK(fabsf(output[i*2]-sign*.0625f)<.000001f);
            CHECK(fabsf(output[i*2+1]-sign*.03125f)<.000001f);
        }
        smbita_dsp_shutdown();
    }
    /* A delayed render must account for PCM already queued and ticks waiting
     * for the mixer, allowing only one new tick after one block drains. */
    CHECK(smbita_dsp_init(NULL));
    const unsigned ticks_at_target = SMBITA_DSP_TARGET_FRAMES / ADSP_TICK_FRAMES;
    CHECK(smbita_dsp_tick_budget() == ticks_at_target);
    for (unsigned i = 0; i < ticks_at_target; ++i) adsp_tick();
    CHECK(smbita_dsp_tick_budget() == 0);
    adsp_flush();
    smbita_dsp_process();
    CHECK(smbita_dsp_tick_budget() == 0);
    CHECK(smbita_dsp_read(output, ADSP_TICK_FRAMES) == ticks_at_target * ADSP_TICK_FRAMES);
    CHECK(smbita_dsp_tick_budget() == 1);
    /* Even an unbudgeted burst must stay below the PCM ring limit. */
    for (unsigned i = 0; i < 80; ++i) adsp_tick();
    adsp_flush();
    smbita_dsp_process();
    const unsigned fill = smbita_dsp_read(output, ADSP_TICK_FRAMES);
    CHECK(fill <= SMBITA_DSP_MAX_FILL_FRAMES);
    CHECK(fill + ADSP_TICK_FRAMES > SMBITA_DSP_MAX_FILL_FRAMES);
    smbita_dsp_shutdown();
    fprintf(report,"DSP PCM/queue/lifecycle checks passed: %u checks; not game audio approval\n",checks);
    return 0;
#undef CHECK
}
