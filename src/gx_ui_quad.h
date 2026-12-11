#ifndef SMBITA_GX_UI_QUAD_H
#define SMBITA_GX_UI_QUAD_H

/* Texture, blend and depth state travel through the existing ordered backend
 * setters. The command owns the remaining shader inputs and explicit UVs. */
typedef struct {
    float proj[16], mv[16];
    float tev_c0[4], tev_c1[4];
    int acmp[4];
    float efb_scale[2];
} SmbitaUiQuadState;

typedef struct {
    SmbitaUiQuadState state;
    float position[4][2], uv[4][2], z;
} SmbitaUiQuad;

#endif
