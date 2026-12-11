/* Only linked by the diagnostic entry point. Checks stay active in Release. */
#include "runtime_probe.h"
#include "vita_input.h"
#include "input.h"
#include "gx_hfr.h"
#include "gc_clock.h"
#include <string.h>

extern void fn_8000A730(void *dst);
extern void fn_8000A75C(const void *src);
extern int8_t lbl_80081AC0[4][8][2];
extern ControllerInfo lbl_80145210[4];
extern int g_hfr_kcap;
static unsigned gpu_calls;
static void mock_begin(void){++gpu_calls;}

int smbita_runtime_probe(FILE *report)
{
    unsigned checks=0;
#define CHECK(x) do{++checks;if(!(x)){fprintf(report,"runtime check FAILED %s:%d: %s\n",__FILE__,__LINE__,#x);return 1;}}while(0)
    input_init();
    SmbitaPadSample sample={0,128,128,128,128,1};
    smbita_input_sample(&sample);
    CHECK(pad_status_groups[0].status[0].err==0);
    for(unsigned i=1;i<4;++i)CHECK(pad_status_groups[i].status[0].err==-1);
    const unsigned map[][2]={
        {SMB_PAD_CROSS,PAD_BUTTON_A},{SMB_PAD_CIRCLE,PAD_BUTTON_B},
        {SMB_PAD_SQUARE,PAD_BUTTON_X},{SMB_PAD_TRIANGLE,PAD_BUTTON_Y},
        {SMB_PAD_START,PAD_BUTTON_START},{SMB_PAD_SELECT,PAD_TRIGGER_Z},
        {SMB_PAD_L,PAD_TRIGGER_L},{SMB_PAD_R,PAD_TRIGGER_R},
        {SMB_PAD_UP,PAD_BUTTON_UP},{SMB_PAD_DOWN,PAD_BUTTON_DOWN},
        {SMB_PAD_LEFT,PAD_BUTTON_LEFT},{SMB_PAD_RIGHT,PAD_BUTTON_RIGHT}
    };
    for(unsigned i=0;i<sizeof map/sizeof map[0];++i){
        input_init();sample.buttons=map[i][0];smbita_input_sample(&sample);
        CHECK(pad_status_groups[0].status[0].button==map[i][1]);
        CHECK(pad_status_groups[0].status[2].button==map[i][1]);
        smbita_input_sample(&sample);CHECK(pad_status_groups[0].status[2].button==0);
        sample.buttons=0;smbita_input_sample(&sample);
        CHECK(pad_status_groups[0].status[3].button==map[i][1]);
    }
    sample.buttons=SMB_PAD_L|SMB_PAD_R;smbita_input_sample(&sample);
    CHECK(pad_status_groups[0].status[0].triggerLeft==0x8c && pad_status_groups[0].status[0].triggerRight==0x8c);
    sample.buttons=SMB_PAD_CROSS;smbita_input_sample(&sample);
    CHECK(pad_status_groups[0].status[0].analogA==255 && pad_status_groups[0].status[0].analogB==0);
    for(unsigned i=0;i<24;++i)smbita_input_sample(&sample);
    CHECK(pad_status_groups[0].status[4].button==PAD_BUTTON_A);
    smbita_input_sample(NULL);
    CHECK(pad_status_groups[0].status[0].err==-1 && pad_status_groups[0].status[3].button==PAD_BUTTON_A);
    smbita_input_sample(NULL);CHECK(pad_status_groups[0].status[3].button==0);
    const int poses[][8]={
        {128,128,128,128,0,0,0,0},{255,128,128,128,101,0,60,0},
        {0,128,128,128,-101,0,-60,0},{128,0,128,128,0,101,0,60},
        {128,255,128,128,0,-101,0,-60},{255,0,128,128,71,71,60,60}
    };
    for(unsigned i=0;i<sizeof poses/sizeof poses[0];++i){
        sample=(SmbitaPadSample){0,poses[i][0],poses[i][1],poses[i][2],poses[i][3],1};
        smbita_input_sample(&sample);
        CHECK(lbl_80145210[0].status[0].stickX==poses[i][4] && lbl_80145210[0].status[0].stickY==poses[i][5]);
        CHECK(pad_status_groups[0].status[0].stickX==poses[i][6] && pad_status_groups[0].status[0].stickY==poses[i][7]);
    }
    sample=(SmbitaPadSample){0,128,128,255,128,1};smbita_input_sample(&sample);
    CHECK(lbl_80145210[0].status[0].substickX==92 && pad_status_groups[0].status[0].substickX==60);
    int8_t gates[64],invalid[64]={0};fn_8000A730(gates);fn_8000A75C(invalid);
    CHECK(!memcmp(gates,lbl_80081AC0,sizeof gates));
    gates[0]=42;fn_8000A75C(gates);CHECK(lbl_80081AC0[0][0][0]==42);
    input_init();
    CHECK(smbita_gc_ticks_from_us(0)==0 && smbita_gc_ticks_from_us(1)==40 && smbita_gc_ticks_from_us(2)==81);
    CHECK(smbita_gc_ticks_from_us(1000000)==40500000);
    CHECK(smbita_gc_ticks_from_us(UINT64_C(1000000000000))==UINT64_C(40500000000000));
    SmbitaCalendar date;
    OSTicksToCalendarTime(0,&date);
    CHECK(date.year==2000 && date.mon==0 && date.mday==1 && date.hour==0 && date.sec==0 && date.wday==6);
    OSTicksToCalendarTime(20250000,&date);CHECK(date.msec==500 && date.usec==0);
    OSTicksToCalendarTime(-1,&date);
    CHECK(date.year==1999 && date.mon==11 && date.mday==31 && date.hour==23 && date.min==59 && date.sec==59 && date.msec==999 && date.usec==999);
    CHECK(OSGetTime()>INT64_C(10000000000000000)); /* real time after 2007, not process uptime */
    static const GxGpu gpu={.name="fixed-60 test",.begin_frame=mock_begin};
    gpu_calls=0;hfr_init(&gpu);CHECK(hfr_select()==&gpu && !hfr_active() && g_hfr_cur_fps==60 && g_hfr_kcap==0);
    hfr_tick_begin();pc_hfr_tag_push(1,2);pc_hfr_view(0,NULL);pc_hfr_node_begin(NULL,NULL);
    pc_hfr_node_end();pc_hfr_tag_pop();pc_hfr_cut(1);hfr_tick_end();hfr_note_present();
    CHECK(!hfr_tick_valid() && !hfr_final_pending() && hfr_select()==&gpu && !gpu_calls);
    /* Do not leave a pointer to a local fixture or synthetic held inputs. */
    hfr_init(NULL);input_init();
    fprintf(report,"native runtime adapter checks passed: %u checks (input, clock, fixed60); not gameplay\n",checks);
    return 0;
#undef CHECK
}
