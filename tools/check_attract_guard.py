#!/usr/bin/env python3
"""Check real front-end dispatch, title timeout and explicit transition policy."""
import argparse,re
from pathlib import Path
from adapt_attract_guard import adapt
from check_draw_reuse import function
from check_cached_draws import compile_run

def check(decomp,out):
    original=(decomp/'src/main_loop/adv.c').read_text();edited=adapt(original)
    for name in ('md_adv_func','smd_adv_demo_tick','smd_adv_start_init'):
        assert function(edited,name)==function(original,name)
    tick_source=function(edited,'smd_adv_first_logo_tick')
    assert 'g_SoftStreamStart_with_some_defaults_2(0x28);' in tick_source
    assert 'sub_mode_request = SMBITA_DIRECT_PRESS_START ? 0x15 : 7;' in tick_source
    table=(decomp/'src/main_loop/mode.c').read_text()
    start=table.index('    smd_adv_demo_init,');end=table.index('    smd_adv_title_reinit,',start)
    assert table[start:end].count(',')==14
    code=r'''
#include <assert.h>
#include <stdio.h>
#include "vita_attract_policy.h"
static int sub_mode,sub_mode_request,g_sub_mode3,g_some_other_flags,lbl_1_bss_1534,calls;
static int ready=1,ready_checks,demo_inits,adv_demo_frame_counter,lbl_1_data_30DB;
static int fn_1_EE6C(void){++ready_checks;return ready;}
static void g_init_some_globals_for_adv(void){++demo_inits;}
static void g_something_w_adv_demo_init(void){}
static void fn_1_F660(void){}
static void set_sub_mode_destination(void(*f)(void)){}
static void debug_textdraw_set_pos(int x,int y){}
static void debug_textdraw_vsprintf_buf_1(const char*f,int x){}
static void tick(void){++calls;}
static void (*sub_mode_funcs[28])(void);
static struct {int wideMode,submodeTimer;unsigned courseFlags;}modeCtrl;
static int lbl_1_bss_1538,lbl_1_bss_153C,setup_a,setup_b,demo_preloads,logo_fades;
static int (*smbita_draw_boot_logo)(unsigned, unsigned, unsigned);
static int (*smbita_boot_logo_ready)(unsigned);
static void set_render_mode(int value){assert(value==1);}
static void camera_update_aspect_ratios(void){}
static void fn_1_34828(void){++setup_a;}
static void fn_1_36140(void){++setup_b;}
static void g_set_up_debugtext_buffer(void){}
static void light_init(int n){}
static void dest_all_events(void){}
static void g_something_with_iteratively_freeing_memory(void){}
static void event_init(int n){}
static void load_bmp_by_id(int n){}
static void g_something_with_loading_stages_on_gamestart(void){++demo_preloads;}
static void call_SoundReqID_arg_0(int n){assert(n==0x21);}
static void fade_screen_to_color(int a,int b,int c){++logo_fades;}
'''+function(edited,'smd_adv_demo_init')+'\n'+function(edited,'md_adv_func')+r'''
'''+function(edited,'smd_adv_first_logo_init')+r'''
int main(void){
 for(unsigned i=0;i<28;++i)sub_mode_funcs[i]=tick;
 sub_mode_funcs[7]=smd_adv_demo_init;
 for(int mode=-1;mode<28;++mode){
  sub_mode=mode;sub_mode_request=-1;calls=0;md_adv_func();
  if(mode<=0 || mode>=27){assert(!calls && sub_mode_request==-1);}
  else if(mode==7){assert(!calls && sub_mode_request==(SMBITA_ENABLE_ATTRACT_PLAYBACK?8:21));}
  else{assert(calls==1 && sub_mode_request==-1);}
 }
 for(int busy=0;busy<16;++busy)for(int loaded=0;loaded<2;++loaded){
  g_some_other_flags=busy;ready=loaded;ready_checks=demo_inits=0;sub_mode_request=-1;
  smd_adv_demo_init();
  assert(ready_checks==((busy&10)?0:1));
  if((busy&10)||!loaded)assert(sub_mode_request==-1 && !demo_inits);
  else{assert(sub_mode_request==(SMBITA_ENABLE_ATTRACT_PLAYBACK?8:21));assert(demo_inits==SMBITA_ENABLE_ATTRACT_PLAYBACK);}
 }
 int timer=1200;
 for(unsigned frame=0;frame<10000;++frame){
  timer=smbita_attract_title_timer(timer,-1,-1,4);--timer;
  if(!SMBITA_ENABLE_ATTRACT_PLAYBACK)assert(timer>=31);
 }
 for(int t=-3;t<=1200;++t){
  assert(smbita_attract_title_timer(t,1,-1,4)==t);
  assert(smbita_attract_title_timer(t,-1,9,4)==t);
  assert(smbita_attract_title_timer(t,-1,-1,6)==t);
  if(SMBITA_ENABLE_ATTRACT_PLAYBACK)assert(smbita_attract_title_timer(t,-1,-1,4)==t);
 }
 for(int busy=0;busy<16;++busy){
  g_some_other_flags=busy;sub_mode_request=-1;setup_a=setup_b=demo_preloads=logo_fades=0;
  smd_adv_first_logo_init();
  if(busy&10){assert(sub_mode_request==-1 && !setup_a && !setup_b && !demo_preloads);}
  else{assert(setup_a==1 && setup_b==1 && modeCtrl.wideMode==1);
   assert(sub_mode_request==25 && modeCtrl.submodeTimer==300);
   assert(demo_preloads==!SMBITA_DIRECT_PRESS_START && logo_fades==1);}
 }
 puts(SMBITA_DIRECT_PRESS_START?"SEGA/AV timing and sound setup retained without a demo-stage preload":"Diagnostic boot: original logo initialization and demo preload retained");
 puts(SMBITA_ENABLE_ATTRACT_PLAYBACK?"Attract diagnostic opt-in: original dispatcher and timer retained":"Safe attract: demo redirects to full title initialization, 10000 idle ticks avoid automatic fade, explicit Start/main/submode transitions retained");
}
'''
    compile_run(out,'attract-safe',code)
    compile_run(out,'attract-opt-in',code,['-DSMBITA_ENABLE_ATTRACT_PLAYBACK=1'])
    compile_run(out,'original-boot',code,['-DSMBITA_DIRECT_PRESS_START=0'])

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('decomp',type=Path);p.add_argument('out',type=Path)
    a=p.parse_args();a.out.mkdir(parents=True,exist_ok=True);check(a.decomp,a.out)
