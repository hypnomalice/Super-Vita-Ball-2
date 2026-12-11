#ifndef SMBITA_GX_ALPHA_H
#define SMBITA_GX_ALPHA_H

#include "gx_gpu.h"
#include <stddef.h>

/* Prove that the common 3D GX alpha test passes for this whole draw. */
bool smbita_gx_alpha_test_redundant(const GxDrawCall *draw, unsigned bound_textures, unsigned opaque_textures);

enum { SMBITA_GX_ALPHA_PASSES = 1u, SMBITA_GX_ALPHA_OPAQUE = 2u };
unsigned smbita_gx_alpha_properties(const GxDrawCall *draw, unsigned bound_textures, unsigned opaque_textures);

enum {
    SMBITA_ALPHA_TEST_UNSUPPORTED=1u, SMBITA_ALPHA_TEV_UNSUPPORTED=2u,
    SMBITA_ALPHA_INDIRECT=4u, SMBITA_ALPHA_RASTER_UNKNOWN=8u,
    SMBITA_ALPHA_TEXTURE_MISSING=16u, SMBITA_ALPHA_TEXTURE_SWIZZLE=32u,
    SMBITA_ALPHA_OP_UNSUPPORTED=64u, SMBITA_ALPHA_RANGE_LOW=128u
};
typedef struct { unsigned reasons; int lo, hi; } SmbitaAlphaProof;
typedef struct { uint8_t min_alpha, opaque, one_bit; } SmbitaTextureAlpha;
SmbitaTextureAlpha smbita_gx_texture_alpha(const uint32_t *rgba, size_t pixels);
unsigned smbita_gx_alpha_properties_min(const GxDrawCall *, unsigned bound, unsigned opaque,
                                      const uint8_t minimum[8], SmbitaAlphaProof *proof);
/* all_vertex_alpha_one is metadata from immutable uploaded geometry. */
unsigned smbita_gx_alpha_properties_vertices(const GxDrawCall *, unsigned bound, unsigned opaque,
    const uint8_t minimum[8], int all_vertex_alpha_one, SmbitaAlphaProof *proof);
/* The interpolated vertex alpha floor is valid only for the unlit channel. */
unsigned smbita_gx_alpha_independent(const GxDrawCall *, float vertex_alpha_floor, SmbitaAlphaProof *proof);
bool smbita_gx_alpha_fast_test(const GxDrawConsts *, unsigned *reference_slot);
float smbita_gx_alpha_threshold(const GxDrawConsts *);
bool smbita_gx_alpha_blend_zero(const GxDrawConsts *, int depth_update,
                              int blend_type, int src, int dst, int op);
bool smbita_gx_alpha_blend_white(const GxDrawConsts *, int depth_update,
                               int blend_type, int src, int dst, int op);

#endif
