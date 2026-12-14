#ifndef SMBITA_VITA_DEV_MENU_H
#define SMBITA_VITA_DEV_MENU_H
#include "vita_input.h"
void smbita_dev_menu_input(SmbitaPadSample *sample);
int smbita_dev_menu_paused(void);
void smbita_dev_menu_tick(void);
void smbita_dev_menu_draw(void);
void smbita_dev_benchmark_flush(void);
#endif
