#include "platform.h"
#include "gx_gpu.h"
#include "perf.h"
#include "pc_settings.h"
#include <stdio.h>
int g_perf_on=0;
double g_perf_t[PERF_T_COUNT];
long long g_perf_c[PERF_C_COUNT];
long g_dbg_frame_counter;
double g_hfr_present_est_ns=1000000000.0/60.0;
/* Native PS Vita 16:9 widescreen aspect (720x408 hardware-scaled to 960x544).
 * Enable the game's native 16:9 TV mode (modeCtrl.wideMode = 1) once at boot
 * so 3D projection and HUD render in true 16:9 rather than stretched 4:3. */
__attribute__((weak)) int pc_game_wide_mode(void){return 1;}
__attribute__((weak)) void pc_game_set_wide_mode(int wide){(void)wide;}
float pc_settings_output_aspect(void){return pc_game_wide_mode()==1?(960.0f/544.0f):(4.0f/3.0f);}
uint64_t perf_now(void){return platform_get_time_ns();}
uint64_t platform_counter_origin(uint64_t *frequency){if(frequency)*frequency=1000000000;return 0;}
double perf_ms(uint64_t a,uint64_t b){return (double)(b-a)/1000000.0;}
void perf_frame_end(void){++g_dbg_frame_counter;}
void platform_swap_buffers(void){
    /* Keep native 16:9 widescreen active even after Memory Card save loads reset modeCtrl.wideMode. */
    if(pc_game_wide_mode()!=1){pc_game_set_wide_mode(1);}
    /* The final deferred GX batch must be emitted before presenting the EFB. */
    render_end_frame();render_present();perf_frame_end();
}
