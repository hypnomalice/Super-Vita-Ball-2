#!/usr/bin/env python3
"""Verify the actual GXM stage barrier cannot release live GPU buffers."""

import argparse
from pathlib import Path

from check_cached_draws import ROOT, compile_run
from check_draw_reuse import function

source = (ROOT / "src/gx_gxm.c").read_text()
present = function(source, "gxm_present")
assert present.index("sceGxmEndScene(") < present.index("sceGxmDisplayQueueAddEntry(")
assert present.index("sceGxmDisplayQueueAddEntry(") < present.index("finish_dev_stage_barrier(")
assert present.index("gxm.frame_open = 0;") < present.index("finish_dev_stage_barrier(")

fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum {DEFER_RING=8, LOAD_VBO_WAIT=1};
static int dev_stage_barrier, native_packets_enabled, waits, queue_waits, freed, errors, queue_result;
static struct {
    int ready, static_vbo_full, has_last_sh;
    void *ctx;
    unsigned static_vbo_pos, static_vbo_generation, static_bounds[16];
} gxm;
static void smbita_frame_log_submit(const char *s,size_t n){assert(n==strlen(s));}
static void smbita_frame_log_wake_writer(void){}
static uint64_t smbita_load_prof_start(void){return 1;}
static void smbita_load_prof_end(int phase,uint64_t start){assert(phase==LOAD_VBO_WAIT && start==1);}
static void sceGxmFinish(void *context){assert(freed==0);++waits;}
static int sceGxmDisplayQueueFinish(void){assert(waits==1&&freed==0);++queue_waits;return queue_result;}
static void flush_deferred_frees(unsigned slot){assert(queue_waits==1);assert(slot==(unsigned)freed);++freed;}
static void gxm_fail(const char *msg,int rc){assert(rc<0);++errors;}
'''
for name in ("smbita_gxm_dev_stage_barrier", "reset_static_geometry", "finish_dev_stage_barrier"):
    fixture += function(source, name) + "\n"
fixture += r'''
int main(void) {
    assert(smbita_gxm_dev_stage_barrier()==-1);
    gxm.ready=1; gxm.static_vbo_pos=2048; gxm.static_vbo_full=1;
    gxm.static_vbo_generation=4; gxm.has_last_sh=1; gxm.static_bounds[0]=99;
    native_packets_enabled=1;
    assert(smbita_gxm_dev_stage_barrier()==0&&!native_packets_enabled);
    assert(smbita_gxm_dev_stage_barrier()==0&&waits==0&&gxm.static_vbo_pos==2048);
    finish_dev_stage_barrier(-1,0);
    assert(!waits&&!freed&&smbita_gxm_dev_stage_barrier()==-1);
    assert(smbita_gxm_dev_stage_barrier()==0);
    queue_result=-5;
    finish_dev_stage_barrier(0,0);
    assert(waits==1&&queue_waits==1&&!freed&&errors==1&&smbita_gxm_dev_stage_barrier()==-1);
    waits=queue_waits=0;queue_result=0;
    assert(smbita_gxm_dev_stage_barrier()==0);
    finish_dev_stage_barrier(0,0);
    assert(waits==1&&queue_waits==1&&freed==DEFER_RING);
    assert(!gxm.static_vbo_pos&&!gxm.static_vbo_full&&!gxm.has_last_sh&&gxm.static_vbo_generation==5);
    assert(gxm.static_bounds[0]==0&&smbita_gxm_dev_stage_barrier()==1);
    finish_dev_stage_barrier(0,0);
    assert(waits==1&&queue_waits==1&&freed==DEFER_RING);
    puts("Stage barrier waits at EndScene, guards error paths and resets buffers only after GPU/display drain");
}
'''

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    compile_run(args.output, "dev-stage-barrier", fixture)
