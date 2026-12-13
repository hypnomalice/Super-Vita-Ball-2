/* Main Game stage diagnostics. Native FIRST/READY own all scene lifetimes. */
#include "vita_dev_menu.h"
#include "course.h"
#include "mode.h"
#include "pool.h"
#include "vita_config.h"
#include "vita_pgo.h"
#include "vita_touch_ui.h"
#include <stdio.h>
#include <string.h>
#ifdef __vita__
#include <psp2/io/fcntl.h>
#endif

#ifndef SMBITA_BENCHMARK_PATH
#define SMBITA_BENCHMARK_PATH SMBITA_DATA_DIR "/benchmark-checklist.txt"
#endif
#ifndef SMBITA_STAGE_SWEEP_PATH
#define SMBITA_STAGE_SWEEP_PATH SMBITA_DATA_DIR "/all-stage-checklist.txt"
#endif

extern s32 main_mode,sub_mode,main_mode_request,sub_mode_request;
extern u32 g_some_other_flags;
extern s16 g_another_stage_id,current_stage_id;
extern unsigned char stageselect_is_storymode[];
extern unsigned char lbl_1_bss_1744[];
extern struct CourseCommand g_cm_entry_list9[];
extern char current_stage_name[];
extern int g_smth_with_sprite_draw_reqs_widescreen;
void g_some_sprite_reset_gx_state_func(void);
void queue_stage_load(int);
int fn_1_D36C8(void);
void textdraw_reset(void);
void textdraw_set_font(int);
void textdraw_set_scale(float,float);
void textdraw_set_pos(float,float);
void textdraw_set_mul_color(u32);
void textdraw_set_border(void);
void textdraw_printf(const char *,...);

enum { GROUPS=18, TEST_GROUP=GROUPS, MENU_GROUPS=GROUPS+1, MAX_STAGES=300 };
enum { TEST_STABLE_TICKS=120, BENCHMARK_PLAY_TICKS=600, BENCHMARK_TIMEOUT=2400, LAVA_STAGE=14 };
typedef struct {s16 id,floor,difficulty,world,stage;u32 flags;} DevStage;
typedef struct {
 s16 id;
 const char *name;
} BenchmarkStage;
static const BenchmarkStage benchmark_stages[]={
 {1,"Jungle"}, {321,"Space Colony"}, {331,"Electric"}, {238,"Water"},
 {228,"Park"}, {250,"Pot"}, {52,"Gear"}, {284,"Bubble"},
 {300,"Bonus"}, {27,"Whale"}, {348,"Revolution"}, {LAVA_STAGE,"Lava validation"},
};
enum {
 BENCHMARK_COUNT=sizeof benchmark_stages/sizeof benchmark_stages[0],
 TEST_ROWS=BENCHMARK_COUNT+4,
};
enum { BENCHMARK_RUNNING='R', BENCHMARK_DONE='D', BENCHMARK_INTERRUPTED='I', BENCHMARK_RESET='N' };
enum { BENCHMARK_MANUAL, BENCHMARK_TOUR_OFF, BENCHMARK_TOUR_ON, BENCHMARK_QUICK, BENCHMARK_MODES };
static char benchmark_status[BENCHMARK_MODES][BENCHMARK_COUNT];
static unsigned char baseline_sampled[BENCHMARK_COUNT];
static int benchmark_active=-1,benchmark_loaded,benchmark_error;
static int completed_pending=-1;
static unsigned completed_mode;
int smbita_dev_benchmark_active(void) { return benchmark_active >= 0; }
static unsigned benchmark_ticks,benchmark_warm,benchmark_elapsed,benchmark_mode,benchmark_tour;
static DevStage catalog[MAX_STAGES];
static unsigned first[GROUPS],counts[GROUPS],total,group,row;
static unsigned previous,held,suppress;
static int open,pending=-1,packet_test;
static unsigned stable_play;
enum { SWEEP_STAGE_IDS=421, SWEEP_PLAY_TICKS=120, SWEEP_TIMEOUT_MS=30000 };
enum { SWEEP_RUNNING='R', SWEEP_PASS='D', SWEEP_TIMEOUT='T', SWEEP_BARRIER='B',
       SWEEP_RENDER='E', SWEEP_PAUSED='I', SWEEP_INCOMPLETE='X', SWEEP_RESET='N' };
static unsigned sweep_indices[MAX_STAGES], sweep_count;
static char sweep_status[SWEEP_STAGE_IDS];
static int sweep_active=-1, sweep_loaded, sweep_save_failed;
static unsigned sweep_ticks, sweep_errors;
static uint64_t sweep_started, sweep_ready_ms, sweep_play_ms;
extern uint64_t platform_get_ticks_ms(void);
extern unsigned smbita_gx_errors(void) __attribute__((weak));
extern void smbita_frame_log_submit(const char *,size_t) __attribute__((weak));
extern void smbita_frame_log_wake_writer(void) __attribute__((weak));
extern int smbita_gxm_set_native_packets(int) __attribute__((weak));
extern int smbita_gxm_dev_stage_barrier(void) __attribute__((weak));
static const char *labels[GROUPS]={"Beginner","Advanced","Expert","Beginner Extra",
 "Advanced Extra","Expert Extra","Master","Master Extra","Story World 1",
 "Story World 2","Story World 3","Story World 4","Story World 5","Story World 6",
 "Story World 7","Story World 8","Story World 9","Story World 10"};

static void init_catalog(void) {
 if(total)return;
 for(unsigned g=0;g<GROUPS;++g) {
  first[g]=total;
  if(g<8) {
   unsigned floor=0;
   for(const struct CourseCommand *c=cm_courses[g];c->opcode!=CMD_COURSE_END;++c) {
    if(c->opcode!=CMD_FLOOR || c->type!=FLOOR_STAGE_ID)continue;
    ++floor;if(total==MAX_STAGES)break;
    unsigned flags=g==7?COURSE_FLAG_MASTER_EXTRA:g==6?COURSE_FLAG_MASTER:g>=3?COURSE_FLAG_EXTRA:0;
    catalog[total++]=(DevStage){c->value,floor,g<6?g%3:2,-1,-1,flags};++counts[g];
   }
  } else {
   unsigned world=g-8;
   for(int s=0;s<get_world_stage_count(world) && total<MAX_STAGES;++s) {
    catalog[total++]=(DevStage){get_story_mode_stage_id(world,s),1,0,world,s,0};++counts[g];
   }
  }
 }
 unsigned char seen[SWEEP_STAGE_IDS]={0};
 for(unsigned i=0;i<total;++i) {
  const unsigned id=(unsigned)catalog[i].id;
  if(id && id<SWEEP_STAGE_IDS && !seen[id]) {
   seen[id]=1;
   sweep_indices[sweep_count++]=i;
  }
 }
}

static int available(void) {
 if(main_mode_request!=-1 || sub_mode_request!=-1 || (g_some_other_flags&0xA) || fn_1_D36C8())return 0;
 return (main_mode==0 && sub_mode==0x14) || (main_mode==1) ||
        (main_mode==2 && (sub_mode==0x31 || sub_mode==0x33 || sub_mode==0x35));
}
int smbita_dev_menu_paused(void) {return open || pending>=0;}

static void test_log(const char *event,int stage) {
 char line[144];
 int n=snprintf(line,sizeof line,"GXM dev_test event=%s stage_id=%d packets=%d",
                event,stage,packet_test);
 if(n>0 && (size_t)n<sizeof line && smbita_frame_log_submit)
  smbita_frame_log_submit(line,(size_t)n);
}

static void benchmark_log(const char *event,int index) {
 char line[144];
 int n=snprintf(line,sizeof line,"GXM benchmark event=%s stage_id=%d play_ticks=%u tour=%u packets=%d",
                event,benchmark_stages[index].id,benchmark_ticks,benchmark_mode,
                benchmark_mode==BENCHMARK_TOUR_ON);
 if(n>0 && (size_t)n<sizeof line && smbita_frame_log_submit)
  smbita_frame_log_submit(line,(size_t)n);
 if(smbita_frame_log_wake_writer)smbita_frame_log_wake_writer();
}

static void benchmark_restore(void) {
 if(benchmark_loaded)return;
 benchmark_loaded=1;
 FILE *file=fopen(SMBITA_BENCHMARK_PATH,"r");
 if(!file)return;
 char line[80];
 while(fgets(line,sizeof line,file)) {
  int id;
  unsigned mode=BENCHMARK_MANUAL;
  char state,end;
  if(sscanf(line,"v1 %d %c%c",&id,&state,&end)!=3 &&
     sscanf(line,"v2 %u %d %c%c",&mode,&id,&state,&end)!=4)continue;
  if((end!='\n' && !(end=='\r' && strchr(line,'\n'))) || mode>=BENCHMARK_MODES)continue;
  if(mode!=BENCHMARK_MANUAL && id==0 && state==BENCHMARK_RESET) {
   memset(benchmark_status[mode],0,sizeof benchmark_status[mode]);
   continue;
  }
  if(state!=BENCHMARK_RUNNING && state!=BENCHMARK_DONE && state!=BENCHMARK_INTERRUPTED)continue;
  for(unsigned i=0;i<BENCHMARK_COUNT;++i) {
   if(benchmark_stages[i].id!=id)continue;
   benchmark_status[mode][i]=state==BENCHMARK_RUNNING?BENCHMARK_INTERRUPTED:state;
   if(mode==BENCHMARK_MANUAL && state==BENCHMARK_DONE)baseline_sampled[i]=1;
  }
 }
 fclose(file);
}

static int append_checklist(const char *path,const char *record,int length) {
#ifdef __vita__
 SceUID file=sceIoOpen(path,SCE_O_WRONLY|SCE_O_APPEND|SCE_O_CREAT,0666);
 if(file<0)return 0;
 int synced=sceIoWrite(file,record,length)==length && sceIoSyncByFd(file,0)>=0;
 int closed=sceIoClose(file)>=0;
 if(!synced || !closed)return 0;
#else
 FILE *file=fopen(path,"a");
 if(!file)return 0;
 int written=fwrite(record,1,(size_t)length,file)==(size_t)length;
 int closed=fclose(file)==0;
 if(!written || !closed)return 0;
#endif
 return 1;
}

static int benchmark_append(unsigned mode,int stage,char state) {
 /* A leading newline isolates a torn record left by a hard shutdown. */
 char record[24];
 const int length=snprintf(record,sizeof record,"\nv2 %u %d %c\n",mode,stage,state);
 return length>0 && (size_t)length<sizeof record && append_checklist(SMBITA_BENCHMARK_PATH,record,length);
}

static int benchmark_save(int index,char state) {
 if(state==BENCHMARK_DONE && main_mode==2 && sub_mode==0x33) {
  completed_pending=index;
  completed_mode=benchmark_mode;
 } else if(!benchmark_append(benchmark_mode,benchmark_stages[index].id,state))return 0;
 benchmark_status[benchmark_mode][index]=state;
 if(benchmark_mode==BENCHMARK_MANUAL && state==BENCHMARK_DONE)baseline_sampled[index]=1;
 return 1;
}

void smbita_dev_benchmark_flush(void) {
 if(completed_pending<0)return;
 const int index=completed_pending;
 completed_pending=-1;
 if(benchmark_append(completed_mode,benchmark_stages[index].id,BENCHMARK_DONE))return;
 benchmark_status[completed_mode][index]=BENCHMARK_INTERRUPTED;
 if(completed_mode==BENCHMARK_MANUAL)baseline_sampled[index]=0;
 benchmark_error=1;
 benchmark_tour=0;
}

static void benchmark_end(char state) {
 if(benchmark_active<0)return;
 if(benchmark_mode==BENCHMARK_TOUR_ON && smbita_gxm_set_native_packets)
  smbita_gxm_set_native_packets(0);
 if(state==BENCHMARK_DONE && benchmark_mode==BENCHMARK_MANUAL)
  smbita_pgo_checkpoint(benchmark_stages[benchmark_active].id);
 benchmark_error=!benchmark_save(benchmark_active,state);
#ifdef SMBITA_PGO_GENERATE
 if(!benchmark_error && state==BENCHMARK_DONE && benchmark_tour &&
    benchmark_mode==BENCHMARK_TOUR_OFF && benchmark_active==BENCHMARK_COUNT-1)
  smbita_pgo_checkpoint(benchmark_stages[benchmark_active].id);
#endif
 if(benchmark_error)benchmark_status[benchmark_mode][benchmark_active]=BENCHMARK_INTERRUPTED;
 if(benchmark_error || state!=BENCHMARK_DONE)benchmark_tour=0;
 benchmark_log(benchmark_error?"save_failed":state==BENCHMARK_DONE?"complete":"interrupted",
               benchmark_active);
 benchmark_active=-1;
 benchmark_ticks=benchmark_warm=benchmark_elapsed=0;
}

static int benchmark_next(unsigned mode) {
 for(int i=0;i<BENCHMARK_COUNT;++i) {
  int stage=benchmark_stages[i].id;
  if(mode==BENCHMARK_QUICK && stage!=1 && stage!=238 && stage!=LAVA_STAGE)continue;
  if(mode==BENCHMARK_MANUAL && (benchmark_stages[i].id==LAVA_STAGE || baseline_sampled[i]))continue;
  if(!benchmark_status[mode][i] ||
     ((mode==BENCHMARK_TOUR_OFF || mode==BENCHMARK_TOUR_ON) &&
      benchmark_status[mode][i]==BENCHMARK_INTERRUPTED))return i;
 }
 return -1;
}

static unsigned benchmark_tour_samples(unsigned mode) {
 unsigned samples=0;
 for(unsigned i=0;i<BENCHMARK_COUNT;++i)samples+=benchmark_status[mode][i]==BENCHMARK_DONE;
 return samples;
}

static int stage_one_play(void) {
 return main_mode==2 && sub_mode==0x33 && current_stage_id==1 && available();
}

static void set_packet_test(int enabled) {
 packet_test=enabled;
 if(smbita_gxm_set_native_packets)smbita_gxm_set_native_packets(enabled?1:0);
 test_log(enabled?"packets_on":"packets_off",current_stage_id);
}

static void select_stage(unsigned i) {
 if(packet_test)set_packet_test(0);
 stable_play=0;
 pending=(int)i;
 open=0;
 suppress=1;
}

static void benchmark_select(int index,unsigned mode) {
 if(index<0)return;
 for(unsigned i=0;i<total;++i) {
  if(catalog[i].id!=benchmark_stages[index].id)continue;
  benchmark_end(BENCHMARK_INTERRUPTED);
  benchmark_mode=mode;
  benchmark_error=!benchmark_save(index,BENCHMARK_RUNNING);
  if(benchmark_error)return;
  benchmark_active=index;
  benchmark_log("selected",index);
  select_stage(i);
  return;
 }
}

static void benchmark_start_fresh(unsigned mode) {
 benchmark_restore();
 benchmark_end(BENCHMARK_INTERRUPTED);
 benchmark_error=!benchmark_append(mode,0,BENCHMARK_RESET);
 if(benchmark_error)return;
 memset(benchmark_status[mode],0,sizeof benchmark_status[mode]);
 benchmark_select(benchmark_next(mode),mode);
 if(benchmark_active>=0)benchmark_tour=mode;
}

static unsigned sweep_gxm_errors(void) {
 return smbita_gx_errors?smbita_gx_errors():0;
}

static int sweep_record(unsigned stage,char state,uint64_t elapsed) {
 char record[112];
 const int length=snprintf(record,sizeof record,"\nAS1 %u %c %llu %llu %llu %u %u\n",stage,state,
     (unsigned long long)elapsed,(unsigned long long)sweep_ready_ms,(unsigned long long)sweep_play_ms,
     sweep_ticks,stage && state!=SWEEP_RUNNING?sweep_gxm_errors()-sweep_errors:0);
 if(length<=0 || (size_t)length>=sizeof record || !append_checklist(SMBITA_STAGE_SWEEP_PATH,record,length)) {
  sweep_save_failed=1;
  return 0;
 }
 if(stage) sweep_status[stage]=state;
 if(smbita_frame_log_submit && stage) {
  char line[108];
  const int n=snprintf(line,sizeof line,"GXM stage_sweep stage_id=%u status=%c elapsed_ms=%llu play_ticks=%u",
                      stage,state,(unsigned long long)elapsed,sweep_ticks);
  if(n>0 && (size_t)n<sizeof line) smbita_frame_log_submit(line,(size_t)n);
 }
 return 1;
}

static void sweep_restore(void) {
 if(sweep_loaded)return;
 sweep_loaded=1;
 FILE *file=fopen(SMBITA_STAGE_SWEEP_PATH,"r");
 if(!file)return;
 char line[112];
 while(fgets(line,sizeof line,file)) {
  unsigned id,ticks,errors;
  unsigned long long elapsed,ready,play;
  char state,end;
  if(sscanf(line,"AS1 %u %c %llu %llu %llu %u %u%c",&id,&state,&elapsed,&ready,&play,&ticks,&errors,&end)!=8 ||
     end!='\n' || id>=SWEEP_STAGE_IDS) continue;
  if(!id && state==SWEEP_RESET) memset(sweep_status,0,sizeof sweep_status);
  if(id && strchr("RDTBEIX",state)) sweep_status[id]=state;
 }
 fclose(file);
}

static int sweep_next(void) {
 for(unsigned i=0;i<sweep_count;++i) {
  const char state=sweep_status[catalog[sweep_indices[i]].id];
  if(!state || state==SWEEP_PAUSED)return (int)i;
 }
 return -1;
}

static void sweep_select(int index) {
 const unsigned entry=sweep_indices[index];
 sweep_ticks=0;
 sweep_started=platform_get_ticks_ms();
 sweep_ready_ms=sweep_play_ms=0;
 sweep_errors=sweep_gxm_errors();
 if(!sweep_record(catalog[entry].id,SWEEP_RUNNING,0))return;
 sweep_active=index;
 select_stage(entry);
}

static void sweep_start(void) {
 sweep_restore();
 sweep_save_failed=0;
 /* A start record without a result can come from a crash or exiting the app. */
 for(unsigned i=0;i<sweep_count;++i) {
  const unsigned id=catalog[sweep_indices[i]].id;
  if(sweep_status[id]==SWEEP_RUNNING && !sweep_record(id,SWEEP_INCOMPLETE,0))return;
 }
 int index=sweep_next();
 if(index<0) {
  if(!sweep_count || !sweep_record(0,SWEEP_RESET,0))return;
  memset(sweep_status,0,sizeof sweep_status);
  index=sweep_next();
 }
 benchmark_tour=0;
 benchmark_end(BENCHMARK_INTERRUPTED);
 sweep_select(index);
}

static void sweep_stop(char state,uint64_t elapsed) {
 const unsigned id=catalog[sweep_indices[sweep_active]].id;
 sweep_record(id,state,elapsed);
 sweep_active=-1;
 pending=-1;
 open=available();
 suppress=1;
}

static void sweep_tick(void) {
 if(sweep_active<0)return;
 const unsigned id=catalog[sweep_indices[sweep_active]].id;
 const uint64_t elapsed=platform_get_ticks_ms()-sweep_started;
 if(elapsed>=SWEEP_TIMEOUT_MS) {
  sweep_stop(SWEEP_TIMEOUT,elapsed);
  return;
 }
 if(pending>=0 || main_mode!=2 || (unsigned)current_stage_id!=id)return;
 if(!sweep_ready_ms && (sub_mode==0x31 || sub_mode==0x32)) sweep_ready_ms=elapsed?elapsed:1;
 if(!sweep_ready_ms || sub_mode!=0x33 || !available()) {
  sweep_ticks=0;
  sweep_play_ms=0;
  return;
 }
 if(!sweep_ticks) sweep_play_ms=elapsed;
 if(++sweep_ticks<SWEEP_PLAY_TICKS)return;
 const char verdict=sweep_gxm_errors()==sweep_errors?SWEEP_PASS:SWEEP_RENDER;
 sweep_stop(verdict,elapsed);
 const int next=sweep_next();
 if(!sweep_save_failed && next>=0) sweep_select(next);
}

static void test_select(void) {
 if(row==TEST_ROWS-1) {
  if(benchmark_active>=0)return;
  if(packet_test || (stage_one_play() && stable_play>=TEST_STABLE_TICKS)) {
   set_packet_test(!packet_test);
   open=0;
   suppress=1;
  }
 } else if(row>=BENCHMARK_COUNT+1) {
  unsigned mode=row==BENCHMARK_COUNT+1?BENCHMARK_TOUR_OFF:BENCHMARK_TOUR_ON;
  if(mode==BENCHMARK_TOUR_ON)
   for(unsigned i=0;i<BENCHMARK_COUNT;++i)if(!baseline_sampled[i])return;
  if(benchmark_tour_samples(mode)==BENCHMARK_COUNT) {
   benchmark_error=!benchmark_append(mode,0,BENCHMARK_RESET);
   if(benchmark_error)return;
   memset(benchmark_status[mode],0,sizeof benchmark_status[mode]);
  }
  benchmark_select(benchmark_next(mode),mode);
  if(benchmark_active>=0 && benchmark_mode==mode)benchmark_tour=mode;
 } else {
  int index=row==0?benchmark_next(BENCHMARK_MANUAL):(int)row-1;
  if(index!=benchmark_active)benchmark_select(index,BENCHMARK_MANUAL);
 }
}

extern int smbita_dev_menu_enabled(void) __attribute__((weak));
void smbita_dev_menu_input(SmbitaPadSample *s) {
 unsigned buttons=s->connected?s->buttons:0,edge=buttons&~previous;previous=buttons;
 if(buttons)++held;else held=0;
 int was_open=open;
 const unsigned chord=SMB_PAD_L|SMB_PAD_START;
 const int enabled=!smbita_dev_menu_enabled || smbita_dev_menu_enabled();
 const int toggle=enabled && (buttons&chord)==chord && (edge&chord) && (open || available());
 if(sweep_active>=0 && ((edge&SMB_PAD_CIRCLE) || (enabled && (buttons&chord)==chord && (edge&chord)))) {
  sweep_stop(SWEEP_PAUSED,platform_get_ticks_ms()-sweep_started);
 } else if(toggle && pending<0) {
  if(!open)smbita_dev_benchmark_flush();
  if(benchmark_tour) {
   benchmark_tour=0;
   benchmark_end(BENCHMARK_INTERRUPTED);
  }
  init_catalog();open=!open;suppress=1;
 } else if(open) {
  unsigned repeat=edge;
  const int tapped=smbita_touch_ui_select(SMBITA_TOUCH_DEV);
  if(held>20 && !(held%4))repeat|=buttons&(SMB_PAD_UP|SMB_PAD_DOWN|SMB_PAD_LEFT|SMB_PAD_RIGHT);
  if(repeat&SMB_PAD_LEFT){group=(group+MENU_GROUPS-1)%MENU_GROUPS;row=0;}
  if(repeat&SMB_PAD_RIGHT){group=(group+1)%MENU_GROUPS;row=0;}
  if(edge&SMB_PAD_TRIANGLE) {
   group=TEST_GROUP;row=BENCHMARK_COUNT+1;
   benchmark_start_fresh(BENCHMARK_TOUR_OFF);
  } else if(group==TEST_GROUP) {
   benchmark_restore();
   if(repeat&SMB_PAD_UP)row=(row+TEST_ROWS-1)%TEST_ROWS;
   if(repeat&SMB_PAD_DOWN)row=(row+1)%TEST_ROWS;
   if(edge&SMB_PAD_SELECT)sweep_start();
   else if(edge&SMB_PAD_SQUARE)benchmark_start_fresh(BENCHMARK_QUICK);
   else if(tapped>=0 && tapped<TEST_ROWS) { row=(unsigned)tapped;test_select(); }
   else if(edge&SMB_PAD_CROSS)test_select();
  } else if(counts[group]) {
   if(repeat&SMB_PAD_UP)row=(row+counts[group]-1)%counts[group];
   if(repeat&SMB_PAD_DOWN)row=(row+1)%counts[group];
   const int tapped_row=tapped>=0 && (unsigned)tapped<counts[group];
   if(tapped_row)row=(unsigned)tapped;
   if((tapped_row || (edge&SMB_PAD_CROSS)) && catalog[first[group]+row].id!=LAVA_STAGE) {
    benchmark_end(BENCHMARK_INTERRUPTED);
    select_stage(first[group]+row);
   }
  }
  if(edge&SMB_PAD_CIRCLE){open=0;suppress=1;}
 }
 if(open || was_open || pending>=0 || sweep_active>=0 || suppress) {
  s->buttons=0;s->lx=s->ly=s->rx=s->ry=128;
  if(!buttons && !open && pending<0)suppress=0;
 }
}

void smbita_dev_menu_tick(void) {
 /* Keep the synchronous journal write out of TIMEOVER, GOAL and retries.
  * Opening the picker, selecting a stage and a clean exit also flush it.
  * The all-stage crash recovery journal has independent durable writes. */
 if(open || pending>=0 || main_mode!=2)smbita_dev_benchmark_flush();
 if(stage_one_play() && pending<0) {
  if(!open && stable_play<TEST_STABLE_TICKS)++stable_play;
 } else {
  stable_play=0;
  if(packet_test)set_packet_test(0);
 }
 if(benchmark_active>=0 && pending<0 && !open) {
  int stage=benchmark_stages[benchmark_active].id;
  int is_play=main_mode==2 && sub_mode==0x33 && current_stage_id==stage && available();
  if(benchmark_tour && ++benchmark_elapsed>=BENCHMARK_TIMEOUT) {
   benchmark_end(BENCHMARK_INTERRUPTED);
  } else if(is_play) {
   if(benchmark_tour && benchmark_warm<TEST_STABLE_TICKS) {
    if(++benchmark_warm==TEST_STABLE_TICKS && benchmark_mode==BENCHMARK_TOUR_ON &&
       smbita_gxm_set_native_packets)smbita_gxm_set_native_packets(stage);
   } else {
    if(!benchmark_ticks)benchmark_log("start",benchmark_active);
    if(++benchmark_ticks==BENCHMARK_PLAY_TICKS)benchmark_end(BENCHMARK_DONE);
   }
  } else if(benchmark_ticks && (main_mode!=2 || current_stage_id!=benchmark_stages[benchmark_active].id)) {
   benchmark_end(BENCHMARK_INTERRUPTED);
  } else if(benchmark_tour) {
   benchmark_warm=0;
   if(benchmark_mode==BENCHMARK_TOUR_ON && smbita_gxm_set_native_packets)
    smbita_gxm_set_native_packets(0);
  }
 } else if(benchmark_tour && benchmark_active<0 && !open && pending<0 && available()) {
  int next=benchmark_next(benchmark_tour);
  if(next<0) {
   benchmark_tour=0;
   open=1;
   suppress=1;
  }
  else {
   benchmark_select(next,benchmark_tour);
   if(benchmark_active<0)benchmark_tour=0;
  }
 }
 sweep_tick();
 if(pending<0 || fn_1_D36C8() || main_mode_request!=-1 || sub_mode_request!=-1)return;
 smbita_dev_benchmark_flush();
 if(smbita_gxm_dev_stage_barrier) {
  int ready=smbita_gxm_dev_stage_barrier();
  if(ready<0) {
   test_log("barrier_failed",catalog[pending].id);
   pending=-1;
   benchmark_end(BENCHMARK_INTERRUPTED);
   if(sweep_active>=0) sweep_stop(SWEEP_BARRIER,platform_get_ticks_ms()-sweep_started);
  }
  if(ready<=0)return;
 }
 DevStage d=catalog[pending];pending=-1;
 if(sweep_active>=0)sweep_errors=sweep_gxm_errors();
 test_log("stage_request",d.id);
 if(benchmark_active>=0)benchmark_log("load",benchmark_active);
 /* Match menu_practice_start: one player, native practice course and events.
  * No raw load_stage() or stale actor/camera pointers cross this boundary. */
 in_practice_mode=0;
 g_stage_id_in_practice_mode[0]=(struct PracticeModeStageInfo){d.floor,d.difficulty,d.flags};
 g_some_course_length=1;
 g_something_with_cm_entries_practice_mode();
 g_cm_entry_list9[0].value=d.id;
 in_practice_mode=1;
 modeCtrl.playerCount=1;modeCtrl.currPlayer=0;modeCtrl.gameType=2;
 /* Keep the additional-REL ownership bit until mode_tick purges the old
  * menu module. Clearing it here would bypass its native destruction. */
 modeCtrl.difficulty=d.difficulty;modeCtrl.courseFlags=(modeCtrl.courseFlags&0x200u)|5u;
 modeCtrl.unk30=1;modeCtrl.unk40=0;
 stageselect_is_storymode[0]=d.world>=0;
 mode_info.storyWorld=d.world>=0?d.world:0;mode_info.storyStage=d.stage>=0?d.stage:0;
 if(d.world>=0)modeCtrl.courseFlags|=0x400000;
 memset(lbl_1_bss_1744,0,8);
 for(int i=0;i<4;++i)g_poolInfo.playerPool.statusList[i]=i?0:2;
 init_course();
 mode_info.currStageId=g_another_stage_id=d.id;
 queue_stage_load(d.id);
 main_mode_request=2;sub_mode_request=0x3C;
 printf("SMBITA dev stage id=%d group=%u floor=%d world=%d stage=%d\n",d.id,group,d.floor,d.world,d.stage);
}

void smbita_dev_menu_draw(void) {
 if(!open && sweep_active<0)return;
 /* Called inside native draw_ui after sprites/cards, before its projection
  * restore. Submit immediately rather than filling its 640-request queue. */
 int previous_mode=g_smth_with_sprite_draw_reqs_widescreen;
 g_smth_with_sprite_draw_reqs_widescreen=4;
 g_some_sprite_reset_gx_state_func();
 textdraw_reset();textdraw_set_font(0);textdraw_set_scale(0.65f,0.65f);textdraw_set_border();
 if(!open) {
  textdraw_set_pos(32,78);textdraw_set_mul_color(0xFFFFFFFF);
  textdraw_printf("All-stage check %u/%u   Stage %03d   Circle: stop",
                 (unsigned)sweep_active+1,sweep_count,catalog[sweep_indices[sweep_active]].id);
  textdraw_reset();g_smth_with_sprite_draw_reqs_widescreen=previous_mode;
  return;
 }
 textdraw_set_pos(32,28);textdraw_set_mul_color(0xFFFFFFFF);
 textdraw_printf("SMBITA STAGE DEVELOPER MENU");
 textdraw_set_pos(32,54);textdraw_printf("Left/Right: group   Up/Down: stage");
 textdraw_set_pos(32,77);textdraw_printf("Cross: select   Triangle: full tour   Circle: resume");
 if(group==TEST_GROUP) {
  unsigned done=0;
  for(unsigned i=0;i<BENCHMARK_COUNT;++i)done+=baseline_sampled[i]!=0;
  textdraw_set_pos(32,108);textdraw_printf("Vita Benchmark Checklist  %u/%u sampled",done,BENCHMARK_COUNT);
  unsigned start=(row/10)*10,end=start+10;
  if(end>TEST_ROWS)end=TEST_ROWS;
  for(unsigned i=start;i<end;++i) {
   smbita_touch_ui_area(SMBITA_TOUCH_DEV,i,248,145+(i-start)*25,424,24,-1);
   textdraw_set_pos(40,138+(i-start)*25);textdraw_set_mul_color(i==row?0x00FFFF40:0x00FFFFFF);
   const char *cursor=i==row?">":" ";
   if(!i) {
    int next=benchmark_next(BENCHMARK_MANUAL);
    if(next<0)textdraw_printf("%s No untested stages left",cursor);
    else textdraw_printf("%s Next untested: %03d %s",cursor,benchmark_stages[next].id,benchmark_stages[next].name);
   } else if(i==TEST_ROWS-1) {
    textdraw_printf("%s Stage 1 packets: %s",cursor,packet_test?"on":
       benchmark_active<0 && stage_one_play() && stable_play>=TEST_STABLE_TICKS?"ready":"wait for play");
   } else if(i>=BENCHMARK_COUNT+1) {
    unsigned mode=i==BENCHMARK_COUNT+1?BENCHMARK_TOUR_OFF:BENCHMARK_TOUR_ON;
    unsigned sampled=benchmark_tour_samples(mode);
    textdraw_printf("%s Tour packets %s  %u/%u%s",cursor,mode==BENCHMARK_TOUR_ON?"on":"off",
                     sampled,BENCHMARK_COUNT,mode==BENCHMARK_TOUR_ON && done<BENCHMARK_COUNT?"  [locked]":
                     sampled==BENCHMARK_COUNT?"  [repeat]":"");
   } else {
    const BenchmarkStage *entry=&benchmark_stages[i-1];
    char state=benchmark_status[BENCHMARK_MANUAL][i-1];
    const char *status=baseline_sampled[i-1]?"sampled":
       state==BENCHMARK_INTERRUPTED?"interrupted":state==BENCHMARK_RUNNING?"in progress":"untested";
    textdraw_printf("%s %03d  %s  [%s]",cursor,entry->id,entry->name,status);
   }
  }
  textdraw_set_pos(32,393);textdraw_set_mul_color(0xFFFFFFFF);
  if(benchmark_error)textdraw_printf("Checklist save failed");
  else if(benchmark_active>=0)
   textdraw_printf("Sampling %03d  %u/%u",benchmark_stages[benchmark_active].id,
                   benchmark_ticks,BENCHMARK_PLAY_TICKS);
  else textdraw_printf("Square: Jungle, Water, Lava benchmark");
  sweep_restore();
  unsigned checked=0, issues=0;
  for(unsigned i=0;i<sweep_count;++i) {
   const char state=sweep_status[catalog[sweep_indices[i]].id];
   if(state && state!=SWEEP_PAUSED) {
    ++checked;
    if(state!=SWEEP_PASS)++issues;
   }
  }
  textdraw_set_pos(32,454);
  if(sweep_save_failed)textdraw_printf("All-stage check could not save");
  else textdraw_printf("Select: All-stage check  %u/%u  Issues: %u",checked,sweep_count,issues);
 } else {
  textdraw_set_pos(32,108);textdraw_printf("%s (%u stages)",labels[group],counts[group]);
  unsigned start=(row/10)*10,end=start+10;if(end>counts[group])end=counts[group];
  for(unsigned i=start;i<end;++i) {
   const DevStage *d=catalog+first[group]+i;
   smbita_touch_ui_area(SMBITA_TOUCH_DEV,i,248,145+(i-start)*25,424,24,-1);
   textdraw_set_pos(40,138+(i-start)*25);textdraw_set_mul_color(i==row?0x00FFFF40:0x00FFFFFF);
   textdraw_printf("%s %2u   Stage ID %03d%s",i==row?">":" ",i+1,d->id,
                   d->id==LAVA_STAGE?" [use checklist]":"");
  }
 }
 textdraw_set_pos(32,420);textdraw_set_mul_color(0xFFFFFFFF);
 textdraw_printf("Current: %03d %.35s",current_stage_id,current_stage_name);
 textdraw_reset();g_smth_with_sprite_draw_reqs_widescreen=previous_mode;
}
