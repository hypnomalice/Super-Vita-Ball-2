#ifndef SMBITA_VITA_INPUT_H
#define SMBITA_VITA_INPUT_H
#include <stdint.h>
/* SceCtrl button values, kept platform-header-free for host tests. */
enum {
    SMB_PAD_SELECT=1, SMB_PAD_START=8, SMB_PAD_UP=0x10, SMB_PAD_RIGHT=0x20,
    SMB_PAD_DOWN=0x40, SMB_PAD_LEFT=0x80, SMB_PAD_L=0x100, SMB_PAD_R=0x200,
    SMB_PAD_TRIANGLE=0x1000, SMB_PAD_CIRCLE=0x2000,
    SMB_PAD_CROSS=0x4000, SMB_PAD_SQUARE=0x8000
};
typedef struct {
    uint32_t buttons;
    uint8_t lx,ly,rx,ry;
    int connected;
} SmbitaPadSample;
typedef enum {
    SMBITA_FEEL_VITA, SMBITA_FEEL_VITA_SOFT, SMBITA_FEEL_GC, SMBITA_FEEL_COUNT
} SmbitaStickFeel;
void smbita_map_steering_stick(SmbitaStickFeel feel, float x, float y, int8_t *out_x, int8_t *out_y);
void smbita_input_live_stick(float *raw_x, float *raw_y, int *out_x, int *out_y);
void smbita_input_sample(const SmbitaPadSample *sample);
void input_init(void);
void input_shutdown(void);
void input_poll_gc_pads(void);
#endif
