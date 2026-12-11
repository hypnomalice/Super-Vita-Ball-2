#!/usr/bin/env python3
"""Pace Vita mixer ticks by PCM consumed by the audio device."""
import argparse
from pathlib import Path


def adapt(source: str) -> str:
    decoder = '''        s = (((nib << shift) << 11) + 1024 + c1 * y1 + c2 * y2) >> 11;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;'''
    if source.count(decoder) != 1 or source.count('#include "audio_dsp.h"') != 1:
        raise ValueError('Review the MusyX sample ADPCM decoder')
    source = source.replace('#include "audio_dsp.h"', '#include "audio_dsp.h"\n#include "audio_mixer.h"')
    source = source.replace(decoder, '        s = smbita_dsp_adpcm_sample(nib, shift, c1, c2, y1, y2);')
    old = '''void musyx_frame(void)
{
    static u32 frames, ticksDone;
    u32 target, n;

    dvd_run_deferred_callbacks();
    frames++;
    target = (u32)((u64)frames * 10 / 3);   /* 200 ticks/s at 60 fps */'''
    new = '''#ifdef __vita__
#include <psp2/kernel/processmgr.h>
extern uint64_t g_smbita_prof_au_us;
#endif

void musyx_frame(void)
{
#ifdef __vita__
    const uint64_t _au_t0 = sceKernelGetSystemTimeWide();
    /* The device consumes the mix at 48 kHz. Refill what it consumed and
     * bound post-load bursts. Game ticks and elapsed load time add no debt. */
    u32 target = smbita_dsp_tick_budget();
    u32 n = 0;
#else
    static u32 frames, ticksDone;
    u32 target = (u32)((u64)++frames * 10 / 3);
    u32 n = ticksDone;
#endif
    dvd_run_deferred_callbacks();'''
    if old not in source:
        raise ValueError('Review musyx_shim.c musyx_frame layout')
    source = source.replace(old, new, 1)
    old_loop = '''    for (n = ticksDone; n < target; n++) {
        if (s_inited) {
            streams_tick();'''
    new_loop = '''    for (; n < target; n++) {
        dvd_run_deferred_callbacks();
        if (s_inited) {
            streams_tick();'''
    if old_loop not in source:
        raise ValueError('Review musyx_shim.c musyx_frame loop')
    source = source.replace(old_loop, new_loop, 1)
    old_end = '''    ticksDone = target;
    adsp_flush();
}'''
    new_end = '''#ifndef __vita__
    ticksDone = target;
#endif
    adsp_flush();
#ifdef __vita__
    g_smbita_prof_au_us += sceKernelGetSystemTimeWide() - _au_t0;
#endif
}'''
    if old_end not in source:
        raise ValueError('Review musyx_shim.c musyx_frame end')
    return source.replace(old_end, new_end, 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    result = adapt(args.source.read_text())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(result)


if __name__ == '__main__':
    main()
