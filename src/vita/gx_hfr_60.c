/* The upstream HFR contract at exactly 60 Hz: direct backend, no recording,
 * no deferred draw, no matrix/vertex interpolation. Observer tags carry no
 * state because no replay stream exists. Accidental replay is a hard error. */
#include "gx_hfr.h"
#include <stdio.h>
#include <stdlib.h>
int g_hfr_cur_fps=60;
int g_hfr_kcap=0;
static const GxGpu *backend;
void hfr_init(const GxGpu *real){backend=real;}
const GxGpu *hfr_select(void){return backend;}
int hfr_active(void){return 0;}
void hfr_tick_begin(void){}
void hfr_tick_end(void){}
int hfr_tick_valid(void){return 0;}
int hfr_final_pending(void){return 0;}
void hfr_note_present(void){}
double hfr_gpu_frame_est_ms(void){return 0;}
void hfr_render(float alpha){
    (void)alpha;fprintf(stderr,"SMBITA: HFR replay requested in fixed-60 mode\n");abort();
}
void hfr_note_sync_copy(void *tex,int x,int y,int w,int h,int dw,int dh,int cf,int gpu_ok){
    (void)tex;(void)x;(void)y;(void)w;(void)h;(void)dw;(void)dh;(void)cf;(void)gpu_ok;
}
void pc_hfr_tag_push(unsigned kind,unsigned id){(void)kind;(void)id;}
void pc_hfr_tag_pop(void){}
void pc_hfr_cut(int reason){(void)reason;}
void pc_hfr_view(int camera,const float (*mtx)[4]){(void)camera;(void)mtx;}
void pc_hfr_node_alloc(void *node){(void)node;}
void pc_hfr_node_begin(void *node,void *drawFunc){(void)node;(void)drawFunc;}
void pc_hfr_node_end(void){}
