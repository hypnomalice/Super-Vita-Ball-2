#!/usr/bin/env python3
"""Exercise the actual stage menu against real course tables and API recorders."""
import argparse,re,subprocess
from pathlib import Path
from check_cached_draws import compile_run
ROOT=Path(__file__).resolve().parents[1]

def check(decomp,out):
 out.mkdir(parents=True,exist_ok=True)
 from adapt_ui_vertices import adapt
 bitmap=adapt((decomp/'src/main_loop/bitmap.c').read_text(),'bitmap')
 hook=bitmap.index('if(smbita_dev_menu_draw)smbita_dev_menu_draw();')
 assert bitmap.index('g_something_with_card6();')<hook<bitmap.index('g_smth_with_projection_mtx(projParams);')
 course=(decomp/'src/main_loop/course.c').read_text()
 background=(decomp/'src/main_loop/background.c').read_text()
 # Use owning native tables; do not invent a numeric range of stage IDs.
 tables='\n'.join(re.findall(r'struct (?:CourseCommand|StoryModeStageInfo|StoryModeWorldInfo) \w+\[\]\s*=\s*\{.*?\n\};',course,re.S))
 tables+='\n'+re.search(r'struct CourseCommand \*cm_courses\[\]\s*=\s*\{.*?\n\};',course,re.S)[0]
 tables+='\n'+re.search(r'u8 STAGE_WORLD_THEMES\[\]\s*=\s*\{.*?\n\};',background,re.S)[0]
 headers='\n'.join((decomp/'include'/n).read_text() for n in ('course.h','mode.h','pool.h'))
 headers=re.sub(r'#include "(?:types|mathutil)\.h"','',headers)
 source=(ROOT/'src/vita_dev_menu.c').read_text()
 source=re.sub(r'#include "(?:course|mode|pool)\.h"','',source)
 code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
typedef int32_t s32;typedef uint32_t u32;typedef int16_t s16;typedef uint16_t u16;
typedef int8_t s8;typedef uint8_t u8;typedef int BOOL;typedef struct {float x,y,z;}Vec;
'''+headers+'\n'+tables+r'''
struct ModeControl modeCtrl;struct ModeInfo mode_info;struct PoolInfo g_poolInfo;
int main_mode,sub_mode,main_mode_request=-1,sub_mode_request=-1;
unsigned g_some_other_flags;short g_another_stage_id,current_stage_id;
unsigned char stageselect_is_storymode[32],lbl_1_bss_1744[8];char current_stage_name[128];
int in_practice_mode,g_some_course_length;struct PracticeModeStageInfo g_stage_id_in_practice_mode[6];
static int busy,queued=-1,course_inits,draws,test_records,fence_ready=1,packets_enabled;
static uint64_t test_now;
static unsigned game_errors;
uint64_t platform_get_ticks_ms(void){return test_now;}
unsigned smbita_gx_errors(void){return game_errors;}
int smbita_touch_ui_select(int menu){(void)menu;return -1;}
void smbita_touch_ui_area(int menu,int item,float x,float y,float w,float h,int pivot){}
void smbita_frame_log_submit(const char *line,size_t length){
 assert(length>0&&(strstr(line,"GXM dev_test event=")==line||
                   strstr(line,"GXM benchmark event=")==line||
                   strstr(line,"GXM stage_sweep stage_id=")==line));++test_records;
}
int smbita_gxm_dev_stage_barrier(void){return fence_ready;}
int smbita_gxm_set_native_packets(int enabled){int old=packets_enabled;packets_enabled=enabled;return old;}
int g_smth_with_sprite_draw_reqs_widescreen=2;
void g_some_sprite_reset_gx_state_func(void){}
int fn_1_D36C8(void){return busy;}
void queue_stage_load(int id){queued=id;}
int get_world_stage_count(int w){assert(w>=0&&w<10);return sm_world_info[w].stageCount;}
int get_story_mode_stage_id(int w,int s){assert(s>=0&&s<get_world_stage_count(w));return sm_world_info[w].stages[s].stageId;}
void g_something_with_cm_entries_practice_mode(void){assert(!in_practice_mode);}
void init_course(void){++course_inits;assert(in_practice_mode&&g_some_course_length==1);}
void textdraw_reset(void){}void textdraw_set_font(int n){}void textdraw_set_scale(float a,float b){}
void textdraw_set_pos(float a,float b){}void textdraw_set_mul_color(unsigned c){}void textdraw_set_border(void){}
void textdraw_printf(const char*f,...){assert(g_smth_with_sprite_draw_reqs_widescreen==4);++draws;}
'''+source+r'''
static void pad(unsigned b){SmbitaPadSample s={b,255,0,255,0,1};smbita_dev_menu_input(&s);
 if(open||pending>=0||sweep_active>=0||suppress)assert(!s.buttons&&s.lx==128&&s.ly==128&&s.rx==128&&s.ry==128);}
int main(void){
 unlink(SMBITA_BENCHMARK_PATH);
 rmdir(SMBITA_BENCHMARK_PATH);
 unlink(SMBITA_STAGE_SWEEP_PATH);
 g_poolInfo.playerPool.statusList=g_poolInfo.playerBuf;
 main_mode=0;sub_mode=20;
 pad(SMB_PAD_L);assert(!open);pad(0);
 busy=1;pad(SMB_PAD_L|SMB_PAD_START);assert(!open);pad(0);busy=0;
 main_mode_request=2;pad(SMB_PAD_L|SMB_PAD_START);assert(!open);pad(0);main_mode_request=-1;
 pad(SMB_PAD_L|SMB_PAD_START);assert(open);pad(SMB_PAD_L|SMB_PAD_START);assert(open);pad(0);
 init_catalog();assert(total==240);
 for(unsigned g=0;g<GROUPS;++g){assert(counts[g]);for(unsigned i=0;i<counts[g];++i){
  DevStage d=catalog[first[g]+i];assert(d.id>0&&d.id<398);
  if(g>=8)assert(d.id==get_story_mode_stage_id(g-8,i));
 }}
 smbita_dev_menu_draw();assert(draws>4&&g_smth_with_sprite_draw_reqs_widescreen==2);
 pad(SMB_PAD_UP);assert(row==counts[0]-1);pad(0);pad(SMB_PAD_DOWN);assert(!row);pad(0);
 pad(SMB_PAD_LEFT);assert(group==TEST_GROUP&&!row);pad(0);pad(SMB_PAD_RIGHT);assert(!group);pad(0);
 pad(SMB_PAD_CIRCLE);assert(!open);pad(0);assert(!suppress);
 for(unsigned i=0;i<total;++i){
  pending=i;queued=-1;busy=1;modeCtrl.courseFlags=0x200;smbita_dev_menu_tick();assert(pending==(int)i&&queued==-1);
  busy=0;smbita_dev_menu_tick();assert(pending==-1&&queued==catalog[i].id);
  assert(main_mode_request==2&&sub_mode_request==0x3C&&modeCtrl.gameType==2);
  assert(modeCtrl.courseFlags&0x200);
  assert(g_another_stage_id==queued&&mode_info.currStageId==queued&&g_cm_entry_list9[0].value==queued);
  assert(g_poolInfo.playerBuf[0]==2&&!g_poolInfo.playerBuf[1]&&!g_poolInfo.playerBuf[2]&&!g_poolInfo.playerBuf[3]);
  main_mode_request=sub_mode_request=-1;
 }
 main_mode=0;sub_mode=0x14;
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);pad(SMB_PAD_LEFT);pad(0);assert(open&&group==TEST_GROUP);
 smbita_dev_menu_draw();pad(SMB_PAD_UP);pad(0);assert(row==TEST_ROWS-1);
 pad(SMB_PAD_CROSS);pad(0);assert(open&&!packets_enabled);
 pad(SMB_PAD_DOWN);pad(0);assert(row==0);
 assert(mkdir(SMBITA_BENCHMARK_PATH,0700)==0);
 pad(SMB_PAD_CROSS);pad(0);assert(open&&pending==-1&&benchmark_error);
 assert(rmdir(SMBITA_BENCHMARK_PATH)==0);
 pad(SMB_PAD_CROSS);pad(0);assert(!open&&pending>=0&&catalog[pending].id==1);
 queued=-1;fence_ready=0;smbita_dev_menu_tick();assert(queued==-1&&smbita_dev_menu_paused());
 fence_ready=1;smbita_dev_menu_tick();assert(queued==1&&!packets_enabled);
 main_mode_request=sub_mode_request=-1;main_mode=2;sub_mode=0x33;current_stage_id=1;
 for(unsigned j=0;j<BENCHMARK_PLAY_TICKS-1;++j)smbita_dev_menu_tick();
 assert(benchmark_ticks==BENCHMARK_PLAY_TICKS-1&&benchmark_active==0);
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);smbita_dev_menu_tick();assert(benchmark_ticks==BENCHMARK_PLAY_TICKS-1);
 pad(SMB_PAD_CIRCLE);pad(0);smbita_dev_menu_tick();
 assert(benchmark_active==-1&&baseline_sampled[0]&&pending==-1&&queued==1);
 assert(completed_pending==0);
 sub_mode=0x39;smbita_dev_menu_tick();assert(completed_pending==0);
 sub_mode=0x33;
 for(unsigned j=0;j<TEST_STABLE_TICKS;++j)smbita_dev_menu_tick();
 smbita_dev_menu_tick();assert(pending==-1&&queued==1&&benchmark_next(BENCHMARK_MANUAL)==1);
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);pad(SMB_PAD_UP);pad(0);
 assert(completed_pending==-1);
 pad(SMB_PAD_CROSS);pad(0);assert(!open&&packet_test&&packets_enabled);
 sub_mode=0x35;smbita_dev_menu_tick();assert(!packet_test&&!packets_enabled);
 sub_mode=0x33;pad(SMB_PAD_L|SMB_PAD_START);pad(0);pad(SMB_PAD_DOWN);pad(0);assert(row==0);
 pad(SMB_PAD_CROSS);pad(0);
 queued=-1;fence_ready=-1;smbita_dev_menu_tick();
 assert(queued==-1&&pending==-1&&benchmark_status[BENCHMARK_MANUAL][1]==BENCHMARK_INTERRUPTED);
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);pad(SMB_PAD_CROSS);pad(0);assert(benchmark_active==2);
 fence_ready=1;smbita_dev_menu_tick();assert(queued==331&&benchmark_status[BENCHMARK_MANUAL][2]==BENCHMARK_RUNNING);
 /* Cold boot after an unclean shutdown, with an incomplete trailing write. */
 FILE *file=fopen(SMBITA_BENCHMARK_PATH,"a");assert(file);
 fputs("v1 331",file);assert(fclose(file)==0);
 memset(benchmark_status,0,sizeof benchmark_status);
 memset(baseline_sampled,0,sizeof baseline_sampled);benchmark_loaded=0;benchmark_active=-1;
 benchmark_restore();assert(baseline_sampled[0]);
 assert(benchmark_status[BENCHMARK_MANUAL][1]==BENCHMARK_INTERRUPTED&&
        benchmark_status[BENCHMARK_MANUAL][2]==BENCHMARK_INTERRUPTED);
 assert(benchmark_next(BENCHMARK_MANUAL)==3);
 main_mode_request=sub_mode_request=-1;
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);
 for(unsigned i=0;i<4;++i){pad(SMB_PAD_UP);pad(0);}
 assert(benchmark_stages[row-1].id==LAVA_STAGE);
 pad(SMB_PAD_CROSS);pad(0);assert(!open&&pending>=0&&catalog[pending].id==LAVA_STAGE);
 smbita_dev_menu_tick();assert(queued==LAVA_STAGE&&pending==-1&&!packets_enabled);
 main_mode_request=sub_mode_request=-1;
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);assert(open);
 for(unsigned i=0;i<total;++i)if(catalog[i].id==LAVA_STAGE) {
  for(group=0;group+1<GROUPS&&first[group+1]<=i;++group){}
  row=i-first[group];
  pad(SMB_PAD_CROSS);pad(0);assert(open&&pending==-1);
 }
 static const int themes[]={19,22,23,18,20,21,24,25,26,32,23,17};
 for(unsigned i=0;i<BENCHMARK_COUNT;++i) {
  int found=0;
  for(unsigned j=0;j<total;++j)found|=catalog[j].id==benchmark_stages[i].id;
  assert(found&&STAGE_WORLD_THEMES[benchmark_stages[i].id]==themes[i]);
 }
 group=TEST_GROUP;row=BENCHMARK_COUNT+2;
 pad(SMB_PAD_CROSS);pad(0);assert(open&&!benchmark_tour&&pending==-1);
 memset(baseline_sampled,1,sizeof baseline_sampled);
 pad(SMB_PAD_CROSS);pad(0);assert(!open&&benchmark_tour==BENCHMARK_TOUR_ON&&pending>=0);
 smbita_dev_menu_tick();assert(queued==1&&!packets_enabled);
 main_mode_request=sub_mode_request=-1;current_stage_id=1;sub_mode=0x33;
 for(unsigned i=0;i<TEST_STABLE_TICKS-1;++i)smbita_dev_menu_tick();
 assert(!packets_enabled&&!benchmark_ticks);
 smbita_dev_menu_tick();assert(packets_enabled==1&&!benchmark_ticks);
 for(unsigned i=0;i<BENCHMARK_PLAY_TICKS;++i)smbita_dev_menu_tick();
 assert(!packets_enabled&&benchmark_status[BENCHMARK_TOUR_ON][0]==BENCHMARK_DONE);
 smbita_dev_menu_tick();assert(queued==321&&!packets_enabled);
 main_mode_request=sub_mode_request=-1;current_stage_id=321;
 for(unsigned i=0;i<TEST_STABLE_TICKS;++i)smbita_dev_menu_tick();
 assert(packets_enabled==321);
 pad(SMB_PAD_L|SMB_PAD_START);pad(0);assert(open&&!packet_test&&!packets_enabled&&!benchmark_tour);
 assert(benchmark_status[BENCHMARK_TOUR_ON][1]==BENCHMARK_INTERRUPTED);
 memset(benchmark_status[BENCHMARK_TOUR_ON],BENCHMARK_DONE,BENCHMARK_COUNT);
 pad(SMB_PAD_CROSS);pad(0);assert(!open&&benchmark_tour==BENCHMARK_TOUR_ON);
 assert(pending>=0&&catalog[pending].id==1&&benchmark_tour_samples(BENCHMARK_TOUR_ON)==0);
 memset(benchmark_status[BENCHMARK_TOUR_ON],BENCHMARK_DONE,BENCHMARK_COUNT);
 benchmark_loaded=0;benchmark_restore();
 assert(benchmark_tour_samples(BENCHMARK_TOUR_ON)==0);
 pending=-1;benchmark_end(BENCHMARK_INTERRUPTED);
 open=1;row=0;pad(SMB_PAD_SQUARE);pad(0);
 assert(benchmark_tour==BENCHMARK_QUICK&&pending>=0&&catalog[pending].id==1);
 for(unsigned i=0;i<BENCHMARK_COUNT;++i) {
  if(benchmark_stages[i].id==1)benchmark_status[BENCHMARK_QUICK][i]=BENCHMARK_DONE;
 }
 int water=benchmark_next(BENCHMARK_QUICK);
 assert(water>=0&&benchmark_stages[water].id==238);
 benchmark_status[BENCHMARK_QUICK][water]=BENCHMARK_DONE;
 int lava=benchmark_next(BENCHMARK_QUICK);
 assert(lava>=0&&benchmark_stages[lava].id==LAVA_STAGE);
 benchmark_status[BENCHMARK_QUICK][lava]=BENCHMARK_DONE;
 assert(benchmark_next(BENCHMARK_QUICK)==-1&&!packets_enabled);
 /* Previously a partial manual checklist, or an interrupted last stage,
  * could leave the packets-off row with no actionable stage. */
 pending=-1;benchmark_end(BENCHMARK_INTERRUPTED);
 open=1;group=TEST_GROUP;row=BENCHMARK_COUNT+1;
 memset(baseline_sampled,0,sizeof baseline_sampled);
 memset(benchmark_status[BENCHMARK_TOUR_OFF],BENCHMARK_DONE,BENCHMARK_COUNT);
 benchmark_status[BENCHMARK_TOUR_OFF][BENCHMARK_COUNT-1]=BENCHMARK_INTERRUPTED;
 pad(SMB_PAD_CROSS);pad(0);
 assert(!open&&benchmark_tour==BENCHMARK_TOUR_OFF&&catalog[pending].id==LAVA_STAGE);
 pending=-1;benchmark_end(BENCHMARK_INTERRUPTED);
 open=1;group=0;row=0;pad(SMB_PAD_TRIANGLE);pad(0);
 for(unsigned i=0;i<BENCHMARK_COUNT;++i) {
  assert(benchmark_active==(int)i&&!open&&!packets_enabled);
  if(pending>=0)smbita_dev_menu_tick();
  assert(queued==benchmark_stages[i].id);
  current_stage_id=queued;main_mode_request=sub_mode_request=-1;
  for(unsigned tick=0;tick<TEST_STABLE_TICKS+BENCHMARK_PLAY_TICKS;++tick)smbita_dev_menu_tick();
  assert(benchmark_active<0&&benchmark_status[BENCHMARK_TOUR_OFF][i]==BENCHMARK_DONE);
  smbita_dev_menu_tick();
 }
 assert(open&&!benchmark_tour&&benchmark_tour_samples(BENCHMARK_TOUR_OFF)==BENCHMARK_COUNT);
 /* A complete sweep exercises every unique stage through the real queue,
  * verifies READY before sampling PLAY, and records renderer errors. */
 unsigned char covered[SWEEP_STAGE_IDS]={0};
 for(unsigned i=0;i<sweep_count;++i){unsigned id=catalog[sweep_indices[i]].id;assert(!covered[id]);covered[id]=1;}
 for(unsigned i=0;i<total;++i)assert(covered[catalog[i].id]);
 pad(SMB_PAD_SELECT);pad(0);
 for(unsigned i=0;i<sweep_count;++i) {
  const int id=catalog[sweep_indices[i]].id;
  assert(sweep_active==(int)i&&!open&&sweep_status[id]==SWEEP_RUNNING);
  smbita_dev_menu_tick();
  assert(queued==id);
  current_stage_id=queued;main_mode_request=sub_mode_request=-1;
  main_mode=2;sub_mode=0x33;test_now+=16;smbita_dev_menu_tick();assert(!sweep_ticks);
  sub_mode=0x31;test_now+=16;smbita_dev_menu_tick();assert(sweep_ready_ms);
  sub_mode=0x33;
  if(i==5) ++game_errors;
  for(unsigned j=0;j<SWEEP_PLAY_TICKS;++j){test_now+=16;smbita_dev_menu_tick();}
  assert(sweep_status[id]==(i==5?SWEEP_RENDER:SWEEP_PASS));
 }
 assert(open&&sweep_active<0&&sweep_next()<0);
 /* A second sweep keeps the previous journal and resumes around a power loss. */
 pad(SMB_PAD_SELECT);pad(0);assert(sweep_active==0);
 const unsigned initial=catalog[sweep_indices[0]].id;
 pending=sweep_active=-1;open=1;sweep_loaded=0;
 memset(sweep_status,0,sizeof sweep_status);sweep_restore();
 assert(sweep_status[initial]==SWEEP_RUNNING);
 pad(SMB_PAD_SELECT);pad(0);assert(sweep_active==1&&sweep_status[initial]==SWEEP_INCOMPLETE);
 const unsigned second=catalog[sweep_indices[1]].id;
 pad(SMB_PAD_CIRCLE);pad(0);assert(open&&sweep_active<0&&sweep_status[second]==SWEEP_PAUSED&&sweep_next()==1);
 pad(SMB_PAD_SELECT);pad(0);test_now+=SWEEP_TIMEOUT_MS;smbita_dev_menu_tick();
 assert(sweep_active<0&&pending<0&&sweep_status[second]==SWEEP_TIMEOUT);
 pad(SMB_PAD_SELECT);pad(0);const unsigned third=catalog[sweep_indices[2]].id;
 fence_ready=-1;smbita_dev_menu_tick();assert(sweep_active<0&&sweep_status[third]==SWEEP_BARRIER);
 assert(test_records>(int)total);
 assert(unlink(SMBITA_BENCHMARK_PATH)==0);
 assert(unlink(SMBITA_STAGE_SWEEP_PATH)==0);
 printf("PASS: %u unique stages, 12-stage benchmark, sweep error detection and journal recovery\n",sweep_count);
}
'''
 compile_run(out,'dev-menu',code,(f'-DSMBITA_BENCHMARK_PATH="{out.resolve() / "benchmark-checklist.txt"}"',
                                  f'-DSMBITA_STAGE_SWEEP_PATH="{out.resolve() / "all-stage-checklist.txt"}"'))

if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('decomp',type=Path);p.add_argument('out',type=Path);a=p.parse_args();check(a.decomp,a.out)
