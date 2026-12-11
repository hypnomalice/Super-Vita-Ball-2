#ifndef SMBITA_GX_SHADOW_BOUNDS_H
#define SMBITA_GX_SHADOW_BOUNDS_H
#include "gx_bounds.h"

typedef struct {
    float plane[6][4];
    float q[4];
    unsigned count;
} SmbitaShadowBounds;

static inline float smbita_shadow_bound(const SmbitaBounds *box, const float p[4], int maximum) {
    float value = p[3];
    float magnitude = p[3] < 0 ? -p[3] : p[3];
    for (unsigned i = 0; i < 3; ++i) {
        const float term = p[i] * ((p[i] >= 0) == maximum ? box->hi[i] : box->lo[i]);
        value += term;
        magnitude += term < 0 ? -term : term;
    }
    return value + (maximum ? 1.0f : -1.0f) * (magnitude + 1.0f) * 1.0e-5f;
}

static inline int smbita_shadow_bounds_overlap(const SmbitaBounds *box, const SmbitaShadowBounds *shadow) {
    if (!box || !box->valid || !(smbita_shadow_bound(box, shadow->q, 0) > 0.001f)) return 1;
    for (unsigned i = 0; i < shadow->count; ++i)
        if (smbita_shadow_bound(box, shadow->plane[i], 1) < 0.0f) return 0;
    return 1;
}
#endif
