#ifndef SMBITA_GX_VITAGL_H
#define SMBITA_GX_VITAGL_H
#include <stdio.h>
#include <stdint.h>
void smbita_gx_set_report(FILE *report);
unsigned smbita_gx_errors(void);
uint64_t smbita_gx_texture_bytes(void);
unsigned smbita_gx_draw_count(void);
void smbita_gxm_workload_probe_update(int stage_id, int theme, const char *main_mode, const char *sub_mode);
#endif
