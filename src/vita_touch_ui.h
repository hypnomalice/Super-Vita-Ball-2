#ifndef SMBITA_VITA_TOUCH_UI_H
#define SMBITA_VITA_TOUCH_UI_H

enum {
    SMBITA_TOUCH_CHEATS = 0x55,
    SMBITA_TOUCH_OPTIONS = 0x56,
    SMBITA_TOUCH_CONTROLS = 0x57,
    SMBITA_TOUCH_DEADZONE = 0x58,
    SMBITA_TOUCH_STORY = 0x100,
    SMBITA_TOUCH_PAUSE,
    SMBITA_TOUCH_DEV,
};

void smbita_touch_ui_begin(void);
void smbita_touch_ui_area(int menu, int item, float x, float y, float width, float height,
                         int widescreen_pivot);
int smbita_touch_ui_select(int menu);
unsigned smbita_touch_ui_test_tap(int x, int y);

#endif
