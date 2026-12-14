#ifndef SMBITA_GX_BOUNDS_H
#define SMBITA_GX_BOUNDS_H

#include <stddef.h>

typedef struct { float lo[3], hi[3]; int valid; } SmbitaBounds;
typedef struct { float plane[5][4], magnitude[5][4]; int valid; } SmbitaViewPlanes;

void smbita_bounds_make(SmbitaBounds *bounds, const float *vertices,
                        unsigned count, size_t stride_floats);
/* X/Y clip planes and positive W only. Leave the existing depth policy alone. */
void smbita_bounds_planes(SmbitaViewPlanes *planes, const float mv[16], const float proj[16]);
/* 0 outside, 1 intersects/unknown, 2 wholly inside all tested planes. */
int smbita_bounds_classify(const SmbitaBounds *bounds, const SmbitaViewPlanes *view);
int smbita_bounds_visible(const SmbitaBounds *bounds, const SmbitaViewPlanes *planes);

#endif
