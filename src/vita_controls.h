#ifndef SMBITA_VITA_CONTROLS_H
#define SMBITA_VITA_CONTROLS_H
#include "vita_input.h"

enum { SMBITA_CONTROL_ROWS = 9, SMBITA_OPTION_ROWS = 5 };
enum SmbitaOption { SMBITA_FRONT_TOUCH, SMBITA_BACK_TOUCH, SMBITA_RESTART_R,
                    SMBITA_DEV_MENU, SMBITA_STEERING_STICK };
void smbita_controls_load(void);
const char *smbita_control_name(unsigned row);
const char *smbita_control_value(unsigned row);
int smbita_control_change(unsigned row, int direction);
const char *smbita_option_name(unsigned row);
const char *smbita_option_value(unsigned row);
int smbita_option_enabled(enum SmbitaOption option);
int smbita_option_change(unsigned row);
void smbita_controls_pad(SmbitaPadSample *sample);
int smbita_controls_swap_menu(void);
int smbita_gameplay_input_active(void);
int smbita_menu_input_active(void);
void smbita_controls_touch(SmbitaPadSample *sample);

#endif
