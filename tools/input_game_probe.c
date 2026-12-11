/* Diagnostic context for the actual decompiled input.c, not game providers.
 * Mode/player fixtures are never linked into the future full-game target. */
#include "types.h"
#include "input.h"
#include "mode.h"
#include "pool.h"
#include "vita_input.h"
#include <stdio.h>
struct ModeControl modeCtrl;
struct PoolInfo g_poolInfo;
s32 main_mode,sub_mode,lbl_80198BA8;
u32 lbl_80198BA4;
s8 g_active_players[4];
void *g_b_button_handler_for_sel_ngc(void){return NULL;}

int smbita_game_input_probe(FILE *report){
    unsigned checks=0;
#define CHECK(x) do{++checks;if(!(x)){fprintf(report,"game input check FAILED line %d: %s\n",__LINE__,#x);return 1;}}while(0)
    input_init();main_mode=0;sub_mode=0;
    SmbitaPadSample sample={SMB_PAD_CROSS,255,128,128,128,1};
    merged_digital_inputs[5]=0xcafe;merged_analog_inputs[5]=0xbeef;
    smbita_input_sample(&sample);process_inputs();
    CHECK(merged_digital_inputs[0]==0x100 && merged_digital_inputs[2]==0x100);
    CHECK(analog_inputs[0][0]==2 && analog_inputs[0][2]==2);
    CHECK(analog_inputs[0][3]==0); /* slot3 is release, not new-press */
    CHECK(merged_analog_inputs[0]==2 && merged_digital_inputs[5]==0xcafe && merged_analog_inputs[5]==0xbeef);
    for(unsigned i=1;i<=20;++i){
        smbita_input_sample(&sample);process_inputs();
        CHECK(merged_digital_inputs[2]==0);
        CHECK(merged_digital_inputs[4]==(i==20?0x100:0));
    }
    pad_status_groups[0].unk0[0].stickX=20;threshold_analog_inputs();CHECK(analog_inputs[0][0]==2);
    pad_status_groups[0].unk0[0].stickX=15;threshold_analog_inputs();
    CHECK(analog_inputs[0][0]==0 && analog_inputs[0][3]==2);
    sample.buttons=0;sample.lx=128;smbita_input_sample(&sample);process_inputs();
    CHECK(merged_digital_inputs[0]==0 && merged_digital_inputs[3]==0x100);
    smbita_input_sample(NULL);process_inputs();CHECK(merged_digital_inputs[0]==0 && merged_analog_inputs[0]==0);
    input_init();
    fprintf(report,"original game input integration passed: %u checks (merge,edges,repeat,hysteresis)\n",checks);
    return 0;
#undef CHECK
}
