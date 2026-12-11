#!/usr/bin/env python3
"""Retain the real PCM/ADPCM/MusyX mixer while removing desktop device ownership."""
import argparse,re
from pathlib import Path


def once(text,old,new):
    if text.count(old)!=1:raise ValueError('Upstream audio boundary changed: '+old[:70])
    return text.replace(old,new)


def adapt(source):
    text=source.split('#ifdef SMB2_LINK_GAME\n',1)[1].split('#else /* !SMB2_LINK_GAME: placeholder backend */',1)[0]
    begin=text.index('#define MA_IMPLEMENTATION');end=text.index('#include <stdatomic.h>')
    text=text[:begin]+'#include "audio_mixer.h"\n'+text[end:]
    text=text.replace('extern const char *g_audio_wav_arg;\nextern int g_audio_null_arg;\n','')
    begin=text.index('static SDL_Thread *s_thread;');end=text.index('static void wav_header',begin)
    text=text[:begin]+'''static void (*s_wake)(void);
static int s_inited,s_devOk;
static float delayed[ADSP_TICK_FRAMES * 2];
static float delayedPeak,lim=1.0f;
static unsigned ticks_queued;
static atomic_uint ticks_mixed;

'''+text[end:]
    text=once(text,'        static float delayed[ADSP_TICK_FRAMES * 2];\n        static float delayedPeak;\n        static float lim = 1.0f;\n','')
    begin=text.index('static int worker_main(');end=text.index('static void device_cb',begin)
    text=text[:begin]+text[end:]
    text=once(text,'static void device_cb(ma_device *dev, void *out, const void *in, ma_uint32 frames)','uint32_t smbita_dsp_read(float *out, uint32_t frames)')
    text=once(text,'    (void)dev; (void)in;\n','')
    text=once(text,'    if (s_sem)\n        SDL_SemPost(s_sem);','    if (s_wake) s_wake();')
    text=once(text,'    s = (((nib << st->shift) << 11) + 1024 + st->c1 * st->h1 + st->c2 * st->h2) >> 11;\n'
                   '    if (s > 32767) s = 32767;\n    if (s < -32768) s = -32768;',
                   '    s = smbita_dsp_adpcm_sample(nib, st->shift, st->c1, st->c2, st->h1, st->h2);')
    text=once(text,'/* hand to the device; keep latency bounded (drop when >200 ms ahead) */',
                   '/* Guard the PCM ring even if the caller bypasses the scheduling budget. */')
    text=once(text,'if (!s_devOk || fill + ADSP_TICK_FRAMES > OUT_FRAMES || fill > ADSP_RATE / 5)',
                   'if (!s_devOk || fill + ADSP_TICK_FRAMES > SMBITA_DSP_MAX_FILL_FRAMES)')
    text=once(text,'void adsp_tick(void) { q_reserve(CMD_TICK, 0, 0); }',
                   'void adsp_tick(void) { if (q_reserve(CMD_TICK, 0, 0)) ++ticks_queued; }')
    text=once(text,'        case CMD_TICK:\n            render_tick();\n            break;',
                   '        case CMD_TICK:\n            render_tick();\n'
                   '            atomic_fetch_add_explicit(&ticks_mixed, 1, memory_order_release);\n'
                   '            break;')
    text=once(text,'    /* after an underrun, wait for 50 ms of audio before resuming */\n'
                   '    if (!s_outPrimed && fill < ADSP_RATE / 20)',
                   '    /* After an underrun, wait for the Vita buffer to prime. */\n'
                   '    if (!s_outPrimed && fill < SMBITA_DSP_PRIME_FRAMES)')
    text=once(text,'        memset(o, 0, frames * 2 * sizeof(float));\n        return;',
                   '        memset(o, 0, frames * 2 * sizeof(float));\n        return fill;')
    text=once(text,'    atomic_store_explicit(&s_outR, r + n, memory_order_release);\n}',
                   '    atomic_store_explicit(&s_outR, r + n, memory_order_release);\n    return fill;\n}')
    text=once(text, 'static unsigned s_outDroppedTicks, s_outUnderruns;',
                   'static atomic_uint s_outDroppedTicks, s_outUnderruns;')
    for counter in ('s_outDroppedTicks', 's_outUnderruns'):
        text=once(text, f'{counter}++;', f'atomic_fetch_add_explicit(&{counter}, 1, memory_order_relaxed);')
    text=text[:text.index('bool audio_init(void)')]+'''
bool smbita_dsp_init(void (*wake)(void))
{
    if(s_inited)return false;
    s_q=malloc(CMDQ_SIZE);if(!s_q)return false;
    s_qHead=0;atomic_store(&s_qPub,0);atomic_store(&s_qTail,0);
    atomic_store(&s_outW,0);atomic_store(&s_outR,0);
    ticks_queued=0;atomic_store(&ticks_mixed,0);
    memset(s_voices,0,sizeof s_voices);memset(s_streams,0,sizeof s_streams);
    memset(s_auxFn,0,sizeof s_auxFn);memset(s_auxUser,0,sizeof s_auxUser);
    memset(s_auxBuf,0,sizeof s_auxBuf);memset(s_auxBus,0,sizeof s_auxBus);memset(s_auxPrev,0,sizeof s_auxPrev);
    memset(delayed,0,sizeof delayed);delayedPeak=0;lim=1;
    s_outPrimed=0;s_auxFrame=0;s_qDropped=0;s_outDroppedTicks=0;s_outUnderruns=0;
    s_renderedFrames=0;s_clipped=0;s_peak=0;s_limMin=1;s_limTicks=0;
    s_wav=NULL;s_wavFrames=0;s_wake=wake;s_devOk=1;s_inited=1;adsp_set_master(1);
    return true;
}
void smbita_dsp_process(void){if(s_inited)worker_process();}
void smbita_dsp_shutdown(void)
{
    if(!s_inited)return;
    s_wake=NULL;adsp_flush();worker_process();free(s_q);s_q=NULL;
    s_inited=0;s_devOk=0;
}
uint64_t smbita_dsp_rendered_frames(void){return s_renderedFrames;}
unsigned smbita_dsp_tick_budget(void)
{
    /* A mixer tick completing during the snapshot can only raise the
     * estimate. Include commands that are still waiting for the worker. */
    unsigned mixed = atomic_load_explicit(&ticks_mixed, memory_order_acquire);
    unsigned read = atomic_load_explicit(&s_outR, memory_order_acquire);
    unsigned written = atomic_load_explicit(&s_outW, memory_order_acquire);
    unsigned buffered = written - read + (ticks_queued - mixed) * ADSP_TICK_FRAMES;
    return buffered < SMBITA_DSP_TARGET_FRAMES
        ? (SMBITA_DSP_TARGET_FRAMES - buffered) / ADSP_TICK_FRAMES : 0;
}
unsigned audio_underrun_count(void){return atomic_load_explicit(&s_outUnderruns,memory_order_relaxed);}
unsigned audio_dropped_ticks_count(void){return atomic_load_explicit(&s_outDroppedTicks,memory_order_relaxed);}
unsigned audio_qdropped_count(void){return s_qDropped;}
'''
    for forbidden in ('SDL_','ma_device','miniaudio.h','SMB2_LINK_GAME','g_audio_null_arg'):
        if forbidden in text:raise ValueError('Desktop audio dependency remains: '+forbidden)
    return text


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('source',type=Path);ap.add_argument('output',type=Path)
    args=ap.parse_args();text=adapt(args.source.read_text());args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_text(text)
