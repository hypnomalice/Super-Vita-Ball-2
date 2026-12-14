#include "gx_bounds.h"

#include <stdint.h>
#include <string.h>

/* Remain conservative even when the renderer is compiled with fast-math. */
static int finite_float(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}

void smbita_bounds_make(SmbitaBounds *b, const float *v, unsigned count, size_t stride) {
    b->valid = 0;
    if (!v || !count || stride < 3u) return;
    for (unsigned k = 0; k < 3; ++k) b->lo[k] = b->hi[k] = v[k];
    for (unsigned i = 0; i < count; ++i, v += stride) {
        for (unsigned k = 0; k < 3; ++k) {
            float x = v[k];
            if (!finite_float(x)) return;
            if (x < b->lo[k]) b->lo[k] = x;
            if (x > b->hi[k]) b->hi[k] = x;
        }
    }
    b->valid = 1;
}

void smbita_bounds_planes(SmbitaViewPlanes *out, const float mv[16], const float p[16]) {
    out->valid = 0;
    for (unsigned i = 0; i < 16; ++i)
        if (!finite_float(mv[i]) || !finite_float(p[i])) return;
    for (unsigned plane = 0; plane < 5; ++plane) {
        float eye[4];
        unsigned axis = plane / 2;
        float sign = (plane & 1u) ? -1.0f : 1.0f;
        for (unsigned j = 0; j < 4; ++j)
            eye[j] = p[j * 4 + 3] + (plane == 4 ? 0.0f : sign * p[j * 4 + axis]);
        for (unsigned j = 0; j < 4; ++j) {
            float x = mv[j * 4] * eye[0] + mv[j * 4 + 1] * eye[1] +
                      mv[j * 4 + 2] * eye[2] + mv[j * 4 + 3] * eye[3];
            if (!finite_float(x)) return;
            out->plane[plane][j] = x;
            float magnitude = 0;
            for (unsigned k = 0; k < 4; ++k) {
                float w = p[k * 4 + 3], axis_value = plane == 4 ? 0 : p[k * 4 + axis];
                w = (w < 0 ? -w : w) + (axis_value < 0 ? -axis_value : axis_value);
                float m = mv[j * 4 + k];
                magnitude += (m < 0 ? -m : m) * w;
            }
            if (!finite_float(magnitude)) return;
            out->magnitude[plane][j] = magnitude;
        }
    }
    out->valid = 1;
}

static inline int test_bounds(const SmbitaBounds *b, const SmbitaViewPlanes *v, int classify) {
    if (!b->valid || !v->valid) return 1;
    int inside = classify;
    for (unsigned i = 0; i < 5; ++i) {
        const float *p = v->plane[i];
        float largest = p[3], smallest = p[3], magnitude = v->magnitude[i][3];
        for (unsigned j = 0; j < 3; ++j) {
            float term = p[j] * (p[j] >= 0 ? b->hi[j] : b->lo[j]);
            largest += term;
            if (inside) smallest += p[j] * (p[j] >= 0 ? b->lo[j] : b->hi[j]);
            float a = b->lo[j] < 0 ? -b->lo[j] : b->lo[j];
            float z = b->hi[j] < 0 ? -b->hi[j] : b->hi[j];
            magnitude += (a > z ? a : z) * v->magnitude[i][j];
        }
        /* Reject only strictly outside, with a margin much larger than float
         * rounding. Invalid/overflowing transforms always keep the geometry. */
        if (finite_float(largest) && finite_float(magnitude) &&
            largest < -1.0e-5f * (magnitude + 1.0f)) return 0;
        if (inside && (!finite_float(smallest) || !finite_float(magnitude) ||
                       smallest <= 1.0e-5f * (magnitude + 1.0f))) inside = 0;
    }
    return inside ? 2 : 1;
}

int smbita_bounds_visible(const SmbitaBounds *b, const SmbitaViewPlanes *v) {
    return test_bounds(b,v,0);
}

int smbita_bounds_classify(const SmbitaBounds *b, const SmbitaViewPlanes *v) {
    return test_bounds(b,v,1);
}
