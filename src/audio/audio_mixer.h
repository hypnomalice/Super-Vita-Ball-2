#ifndef SMBITA_AUDIO_MIXER_H
#define SMBITA_AUDIO_MIXER_H
#include <stdbool.h>
#include <stdint.h>
#define SMBITA_DSP_PRIME_FRAMES (ADSP_RATE / 32u)
#define SMBITA_DSP_TARGET_FRAMES (ADSP_RATE * 55u / 1000u)
#define SMBITA_DSP_MAX_FILL_FRAMES (ADSP_RATE / 15u)

/* Each DSP block supplies a signed 4-bit sample and a 4-bit scale. */
static inline int16_t smbita_dsp_adpcm_sample(int nibble, unsigned shift,
                                            int32_t c1, int32_t c2, int32_t h1, int32_t h2)
{
    int32_t scaled = nibble * (1 << (shift + 11));
    int64_t prediction = (int64_t)c1 * h1 + (int64_t)c2 * h2;
    int64_t sample = (prediction + scaled + 1024) >> 11;
    if (sample > INT16_MAX) return INT16_MAX;
    if (sample < INT16_MIN) return INT16_MIN;
    return (int16_t)sample;
}

/* Single producer (game), one process consumer (DSP worker), one output
 * consumer (audio thread). Stop/join consumers before shutdown/reinit. */
bool smbita_dsp_init(void (*wake)(void));
void smbita_dsp_process(void);
/* Returns the number of PCM frames queued before this read. */
uint32_t smbita_dsp_read(float *out,uint32_t frames);
void smbita_dsp_shutdown(void);
uint64_t smbita_dsp_rendered_frames(void);
/* Called by the game thread to replace the frames the audio device consumed. */
unsigned smbita_dsp_tick_budget(void);

typedef struct {
    uint32_t count, min, sum, max;
} SmbitaAudioQueueStats;
SmbitaAudioQueueStats smbita_audio_queue_profile(void);
#endif
