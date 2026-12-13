#include "vita_input.h"
#include "input.h"
#include "gc_stick.h"
#include "vita_config.h"
#include "vita_touch_ui.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#ifdef __vita__
#include <psp2/ctrl.h>
_Static_assert(SMB_PAD_CROSS == SCE_CTRL_CROSS && SMB_PAD_L == SCE_CTRL_LTRIGGER &&
    SMB_PAD_UP == SCE_CTRL_UP && SMB_PAD_SELECT == SCE_CTRL_SELECT, "SceCtrl mapping drift");
#endif
_Static_assert(sizeof(PADStatus)==12 && sizeof(ControllerInfo)==60, "GameCube pad ABI");
_Static_assert(offsetof(PADStatus,err)==10, "GameCube connection status ABI");

ControllerInfo pad_status_groups[4];
ControllerInfo lbl_80145210[4];
uint16_t analog_inputs[4][5];
int32_t player_pad_map[14]={0,1,2,3};
uint16_t merged_digital_inputs[6],merged_analog_inputs[6];
int32_t frames_since_last_input_change[4];
int8_t lbl_80081AC0[4][8][2];
static GcsPadConfig config, vita_steering;
static unsigned repeat_count[4];
extern void smbita_dev_menu_input(SmbitaPadSample *) __attribute__((weak));
extern void smbita_controls_pad(SmbitaPadSample *) __attribute__((weak));
extern void smbita_controls_touch(SmbitaPadSample *) __attribute__((weak));
extern int smbita_gameplay_input_active(void) __attribute__((weak));
extern SmbitaStickFeel smbita_controls_stick_feel(void) __attribute__((weak));
extern unsigned smbita_controls_deadzone_pct(void) __attribute__((weak));
extern int smbita_option_enabled(int option) __attribute__((weak));
static float live_stick_raw_x, live_stick_raw_y;

static float axis(uint8_t raw, int invert)
{
    int delta=(int)raw-128;
    float result=delta/(delta<0?128.0f:127.0f);
    return invert?-result:result;
}

void smbita_map_steering_stick(SmbitaStickFeel feel, float x, float y, int8_t *out_x, int8_t *out_y)
{
    const unsigned dz_pct = smbita_controls_deadzone_pct ? smbita_controls_deadzone_pct() : 8u;
    if (feel == SMBITA_FEEL_GC) {
        GcsPadConfig gc = config;
        if (smbita_controls_deadzone_pct) gc.deadzone = (int)dz_pct;
        gcs_map_stick(&gc, GCS_MAIN, x, y, out_x, out_y, NULL);
        return;
    }
    const float radius = sqrtf(x*x + y*y);
    const float deadzone = (float)dz_pct * 0.01f;
    if (radius <= deadzone) {
        *out_x = *out_y = 0;
        return;
    }
    /* Leave a little rim travel for worn mechanisms. The 83% GC gate
     * reaches the game's full-tilt curve on both cardinal and diagonal axes. */
    const float span = 0.95f - deadzone;
    const float fraction = fminf((radius - deadzone) / (span > 0.05f ? span : 0.05f), 1.0f);
    const float scale = powf(fraction, feel == SMBITA_FEEL_VITA_SOFT ? 1.6f : 1.35f) / radius;
    gcs_map_stick(&vita_steering, GCS_MAIN, x * scale, y * scale, out_x, out_y, NULL);
}

void smbita_input_live_stick(float *raw_x, float *raw_y, int *out_x, int *out_y)
{
    const SmbitaStickFeel feel = smbita_controls_stick_feel ? smbita_controls_stick_feel() : SMBITA_FEEL_VITA;
    int8_t mx = 0, my = 0;
    smbita_map_steering_stick(feel, live_stick_raw_x, live_stick_raw_y, &mx, &my);
    gcs_game_stick(&mx, &my, gcs_game_main_gate);
    if (raw_x) *raw_x = live_stick_raw_x;
    if (raw_y) *raw_y = live_stick_raw_y;
    if (out_x) *out_x = (int)mx;
    if (out_y) *out_y = (int)my;
}

void input_init(void)
{
    memset(pad_status_groups,0,sizeof pad_status_groups);
    memset(lbl_80145210,0,sizeof lbl_80145210);
    memset(analog_inputs,0,sizeof analog_inputs);
    memset(merged_digital_inputs,0,sizeof merged_digital_inputs);
    memset(merged_analog_inputs,0,sizeof merged_analog_inputs);
    memset(frames_since_last_input_change,0,sizeof frames_since_last_input_change);
    memset(repeat_count,0,sizeof repeat_count);
    gcs_config_defaults(&config);
    vita_steering = config;
    vita_steering.deadzone = 0;
    vita_steering.sensitivity = 83;
    for(unsigned i=0;i<4;++i){
        memcpy(lbl_80081AC0[i],gcs_game_main_gate,16);
        pad_status_groups[i].status[0].err=-1;
        lbl_80145210[i].status[0].err=-1;
    }
#ifdef __vita__
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
#endif
}

void smbita_input_sample(const SmbitaPadSample *sample)
{
    const SmbitaStickFeel feel = smbita_gameplay_input_active && smbita_controls_stick_feel &&
        smbita_gameplay_input_active() ? smbita_controls_stick_feel() : SMBITA_FEEL_GC;
    for(unsigned i=0;i<4;++i){
        ControllerInfo *pad=&pad_status_groups[i],*raw=&lbl_80145210[i];
        pad->status[1]=pad->status[0];raw->status[1]=raw->status[0];
        PADStatus next={0};next.err=-1;
        if(i==0 && sample && sample->connected){
            next.err=0;
            const unsigned map[][2]={
                {SMB_PAD_CROSS,PAD_BUTTON_A},{SMB_PAD_CIRCLE,PAD_BUTTON_B},
                {SMB_PAD_SQUARE,PAD_BUTTON_X},{SMB_PAD_TRIANGLE,PAD_BUTTON_Y},
                {SMB_PAD_START,PAD_BUTTON_START},{SMB_PAD_SELECT,PAD_TRIGGER_Z},
                {SMB_PAD_L,PAD_TRIGGER_L},{SMB_PAD_R,PAD_TRIGGER_R},
                {SMB_PAD_UP,PAD_BUTTON_UP},{SMB_PAD_DOWN,PAD_BUTTON_DOWN},
                {SMB_PAD_LEFT,PAD_BUTTON_LEFT},{SMB_PAD_RIGHT,PAD_BUTTON_RIGHT}
            };
            for(unsigned k=0;k<sizeof map/sizeof map[0];++k)
                if(sample->buttons&map[k][0])next.button|=map[k][1];
            next.triggerLeft=sample->buttons&SMB_PAD_L?0x8c:0;
            next.triggerRight=sample->buttons&SMB_PAD_R?0x8c:0;
            next.analogA=sample->buttons&SMB_PAD_CROSS?255:0;
            next.analogB=sample->buttons&SMB_PAD_CIRCLE?255:0;
            const int use_right = smbita_option_enabled &&
                (!smbita_gameplay_input_active || !smbita_gameplay_input_active()) &&
                smbita_option_enabled(4);
            live_stick_raw_x = axis(use_right ? sample->rx : sample->lx, 0);
            live_stick_raw_y = axis(use_right ? sample->ry : sample->ly, 1);
            smbita_map_steering_stick(feel,axis(sample->lx,0),axis(sample->ly,1),&next.stickX,&next.stickY);
            gcs_map_stick(&config,GCS_C,axis(sample->rx,0),axis(sample->ry,1),&next.substickX,&next.substickY,NULL);
        }
        raw->status[0]=next;
        raw->status[2]=next;raw->status[2].button=next.button&~raw->status[1].button;
        raw->status[3]=next;raw->status[3].button=raw->status[1].button&~next.button;
        if(!next.err){
            const int8_t (*gate)[2] = feel == SMBITA_FEEL_GC ?
                (const int8_t (*)[2])lbl_80081AC0[i] : gcs_game_main_gate;
            gcs_game_stick(&next.stickX,&next.stickY,gate);
            gcs_game_stick(&next.substickX,&next.substickY,gcs_game_c_gate);
        }
        pad->status[0]=next;
        pad->status[2]=next;pad->status[2].button=next.button&~pad->status[1].button;
        pad->status[3]=next;pad->status[3].button=pad->status[1].button&~next.button;
        if(next.button && next.button==pad->status[1].button){
            if(repeat_count[i]<UINT32_MAX)++repeat_count[i];
            pad->status[4]=next;
            pad->status[4].button=repeat_count[i]>20 && !(repeat_count[i]%4)?next.button:0;
        }else{repeat_count[i]=0;pad->status[4]=pad->status[2];}
    }
}

#ifdef __vita__
static void smbita_sample_stick_rest(const SmbitaPadSample *pad)
{
    extern void smbita_frame_log_submit(const char *, size_t) __attribute__((weak));
    static int remaining = -1;
    static unsigned radius_sq[2];
    if (remaining < 0) {
        FILE *flag = fopen(SMBITA_DATA_DIR "/stick_probe.txt", "r");
        remaining = flag && fgetc(flag) == '1' ? 240 : 0;
        if (flag) fclose(flag);
    }
    if (!remaining || !pad->connected) return;
    const int deltas[2][2] = {{pad->lx - 128, pad->ly - 128}, {pad->rx - 128, pad->ry - 128}};
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned radius = deltas[i][0]*deltas[i][0] + deltas[i][1]*deltas[i][1];
        if (radius > radius_sq[i]) radius_sq[i] = radius;
    }
    if (--remaining == 0 && smbita_frame_log_submit) {
        char line[110];
        const int length = snprintf(line, sizeof line,
            "STICK_REST polls=240 left_radius_raw=%.2f right_radius_raw=%.2f",
            sqrtf((float)radius_sq[0]), sqrtf((float)radius_sq[1]));
        if (length > 0 && (size_t)length < sizeof line) smbita_frame_log_submit(line, (size_t)length);
    }
}
#endif

void input_poll_gc_pads(void)
{
#ifdef __vita__
    SceCtrlData data;
    int present=sceCtrlPeekBufferPositive(0,&data,1)>0;
    SmbitaPadSample sample={0,128,128,128,128,0};
    if(present)sample=(SmbitaPadSample){data.buttons,data.lx,data.ly,data.rx,data.ry,1};
    smbita_sample_stick_rest(&sample);
    /* Opt-in local Vita3K QA scripted input (only active if local_qa.txt exists). */
    static int qa_init = 0, qa_n = 0, qa_isolate = 0;
    static struct { long f0, f1; unsigned btn; unsigned lx, ly; } qa[64];
    if (!qa_init) {
        qa_init = 1;
        FILE *f = fopen(SMBITA_DATA_DIR "/local_qa.txt", "r");
        if (f) {
            while (qa_n < 64 && fscanf(f, "%ld %ld %x %u %u", &qa[qa_n].f0, &qa[qa_n].f1, &qa[qa_n].btn, &qa[qa_n].lx, &qa[qa_n].ly) == 5)
                ++qa_n;
            fclose(f);
            f = fopen(SMBITA_DATA_DIR "/qa_isolate.txt", "r");
            if (f) {
                qa_isolate = fgetc(f) == '1';
                fclose(f);
            }
        }
    }
    if (qa_n > 0) {
        extern long g_dbg_frame_counter;
        extern void platform_request_close(void) __attribute__((weak));
        extern unsigned smbita_touch_ui_test_tap(int, int) __attribute__((weak));
        const unsigned qa_clean_exit = 0x80000000u;
        const unsigned qa_touch = 0x40000000u;
        if (qa_isolate) sample = (SmbitaPadSample){0,128,128,128,128,1};
        sample.connected = 1;
        for (int i = 0; i < qa_n; ++i) {
            if (g_dbg_frame_counter >= qa[i].f0 && g_dbg_frame_counter <= qa[i].f1) {
                if (qa_isolate && (qa[i].btn & qa_clean_exit) && platform_request_close)
                    platform_request_close();
                sample.buttons |= qa[i].btn & ~(qa_clean_exit | qa_touch);
                if (qa_isolate && smbita_touch_ui_test_tap && (qa[i].btn & qa_touch)) {
                    if (g_dbg_frame_counter == qa[i].f0)
                        sample.buttons |= smbita_touch_ui_test_tap(qa[i].lx, qa[i].ly);
                } else {
                    sample.lx = (uint8_t)qa[i].lx;
                    sample.ly = (uint8_t)qa[i].ly;
                }
            }
        }
    }
    if(!qa_isolate && smbita_controls_touch)smbita_controls_touch(&sample);
    if(smbita_dev_menu_input)smbita_dev_menu_input(&sample);
    if(smbita_controls_pad)smbita_controls_pad(&sample);
    smbita_input_sample(&sample);
#else
    /* Host tests inject samples explicitly, never pretend a Vita pad exists. */
    smbita_input_sample(NULL);
#endif
}

void input_shutdown(void){smbita_input_sample(NULL);}
void fn_8000A730(void *dst){memcpy(dst,lbl_80081AC0,sizeof lbl_80081AC0);}
void fn_8000A75C(const void *src){
    const int8_t (*gates)[8][2]=src;
    for(unsigned i=0;i<4;++i)
        if(gates[i][0][0]>0 && gates[i][2][1]>0 && gates[i][4][0]<0 && gates[i][6][1]<0)
            memcpy(lbl_80081AC0[i],gates[i],16);
}
struct StickPoint{int8_t x,y;};
void fn_8000A380(struct StickPoint *point,struct StickPoint *gate){
    gcs_game_stick(&point->x,&point->y,(const int8_t (*)[2])gate);
}
