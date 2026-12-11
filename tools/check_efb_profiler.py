#!/usr/bin/env python3
"""Check EFB timing/counter formatting, reset and profiler-disabled behavior."""
import argparse
from pathlib import Path
from check_cached_draws import ROOT,compile_run
from check_draw_reuse import function

def check(out):
    source=(ROOT/'src/vita_load_prof.c').read_text()
    definitions=source[source.index('static const char *const phase_names'):source.index('void smbita_load_prof_init(')]
    code=r'''
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "vita_load_prof.h"
static int prof_render_owner(void) { return 0; }
'''+definitions+function(source,'smbita_load_prof_format')+r'''
int main(void) {
 char line[SMBITA_FRAME_LOG_ROW],storage[SMBITA_FRAME_LOG_ROW+64];
 smbita_load_prof_enabled=0;smbita_load_prof_efb_fallback(64,16);assert(!efb_empty_calls);
 smbita_load_prof_enabled=1;
 smbita_load_prof_efb_fallback(4096,1024);smbita_load_prof_efb_fallback(704,256);
 window.us[LOAD_EFB_COPY]=4200;slowest.us[LOAD_EFB_COPY]=700;
 size_t n=smbita_load_prof_format(line,sizeof line);
 assert(n && strlen(line)==n && strstr(line," efb_copy_us=4200/700") && strstr(line," efb_empty=2/4800/1280"));
 assert(!efb_empty_calls && !efb_empty_source_pixels && !efb_empty_destination_pixels && !window.us[LOAD_EFB_COPY]);
 n=smbita_load_prof_format(line,sizeof line);
 assert(n && strstr(line," efb_copy_us=0/700") && strstr(line," efb_empty=0/0/0"));
 for(unsigned capacity=1;capacity<=SMBITA_FRAME_LOG_ROW;capacity+=17) {
  memset(storage,0xCD,sizeof storage);
  n=smbita_load_prof_format(storage+32,capacity);
  assert(!n || (n<capacity && strlen(storage+32)==n));
  for(unsigned i=0;i<32;++i)assert((unsigned char)storage[i]==0xCD);
  for(unsigned i=32+capacity;i<sizeof storage;++i)assert((unsigned char)storage[i]==0xCD);
 }
 puts("EFB profiler: inclusive timer, fallback call/pixel counts, disabled mode, window reset and bounded row formatting passed");
}
'''
    (out/'psp2/kernel').mkdir(parents=True,exist_ok=True)
    (out/'psp2/kernel/processmgr.h').write_text('#include <stdint.h>\nuint64_t sceKernelGetSystemTimeWide(void);\n')
    compile_run(out,'efb-profiler',code,['-I',str(out)])

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.mkdir(parents=True,exist_ok=True);check(a.output)
