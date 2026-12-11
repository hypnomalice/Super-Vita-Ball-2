#ifndef SMBITA_STAGE_ASSET_H
#define SMBITA_STAGE_ASSET_H
#include <stddef.h>
#include <stdio.h>
int smbita_stage_asset_open(FILE *,void *,size_t,void *,size_t,float center[3],float *radius);
unsigned smbita_stage_asset_draw(const float *view_matrix);
void smbita_stage_asset_close(void);
#endif
