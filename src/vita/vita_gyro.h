#ifndef SMBITA_VITA_GYRO_H
#define SMBITA_VITA_GYRO_H

#include "vita_input.h"

typedef enum {
    SMBITA_GYRO_OFF = 0,
    SMBITA_GYRO_VERY_LOW,
    SMBITA_GYRO_LOW,
    SMBITA_GYRO_MED,
    SMBITA_GYRO_HIGH,
    SMBITA_GYRO_VERY_HIGH,
    SMBITA_GYRO_COUNT
} SmbitaGyroMode;

void smbita_gyro_shutdown(void);
void smbita_gyro_reset_center(void);
int smbita_gyro_engaged(void);
void smbita_gyro_update(SmbitaPadSample *sample, SmbitaGyroMode mode, int playing, int dev_menu_paused);

#endif
