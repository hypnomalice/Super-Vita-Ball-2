#ifndef SMBITA_VITA_BOOT_STATUS_H
#define SMBITA_VITA_BOOT_STATUS_H

#include <stdint.h>

#define SMBITA_SHADER_LOADING_MESSAGE "compiling shaders, please wait..."
#define SMBITA_NOW_LOADING_LABEL "NOW LOADING"
enum { SMBITA_BOOT_LOADING_MESSAGE = 1, SMBITA_BOOT_LOADING_LABEL = 2 };

int smbita_present_shader_loading(uint32_t *pixels, unsigned pitch);
void smbita_show_disc_error(void);

#endif
