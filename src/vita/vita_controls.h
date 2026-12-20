#ifndef SMBITA_VITA_CONTROLS_H
#define SMBITA_VITA_CONTROLS_H
#include "vita_input.h"
#include "vita_gyro.h"

enum SmbitaOption {
    SMBITA_FRONT_TOUCH = 0,
    SMBITA_BACK_TOUCH = 1,
    SMBITA_RESTART_R = 2,
    SMBITA_DEV_MENU = 3,
    SMBITA_STEERING_STICK = 4,
    SMBITA_STICK_FEEL = 5,
    SMBITA_GYRO_MODE = 6,
    SMBITA_PERF_MODE = 7
};
enum {
    SMBITA_CONTROL_ROWS = 9,
    SMBITA_OPTION_ROWS = SMBITA_PERF_MODE + 1,
    SMBITA_DEADZONE_DEFAULT = 8,
    SMBITA_DEADZONE_MAX = 30
};
enum SmbitaCheat { SMBITA_LIVES_99, SMBITA_CONTINUES_99, SMBITA_MOONJUMP,
                   SMBITA_PRACTICE_STATE, SMBITA_CHEAT_ROWS };
void smbita_controls_load(void);
const char *smbita_control_name(unsigned row);
const char *smbita_control_value(unsigned row);
int smbita_control_change(unsigned row, int direction);
const char *smbita_option_name(unsigned row);
const char *smbita_option_value(unsigned row);
const char *smbita_option_description(unsigned row);
const char *smbita_cheat_name(unsigned row);
const char *smbita_cheat_description(unsigned row);
int smbita_cheat_enabled(enum SmbitaCheat cheat);
int smbita_cheat_change(unsigned row);
int smbita_option_enabled(enum SmbitaOption option);
int smbita_option_change(unsigned row, int direction);
SmbitaStickFeel smbita_controls_stick_feel(void);
SmbitaGyroMode smbita_controls_gyro_mode(void);
const char *smbita_pause_gyro_label(void);
int smbita_pause_gyro_step(int direction);
int smbita_controls_perf_mode(void);
unsigned smbita_controls_deadzone_pct(void);
const char *smbita_controls_deadzone_value(void);
int smbita_controls_deadzone_change(int delta);
int smbita_controls_deadzone_reset(void);
void smbita_controls_pad(SmbitaPadSample *sample);
int smbita_controls_swap_menu(void);
int smbita_gameplay_input_active(void);
int smbita_menu_input_active(void);
void smbita_controls_touch(SmbitaPadSample *sample);

#endif
