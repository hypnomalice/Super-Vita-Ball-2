#include "gx_shadow_bounds.h"
#include "vita_load_prof.h"

extern int smbita_platform_main_view;
extern int smbita_loaded_theme;
extern int smbita_shadow_model_overlap(struct GMAModel *, const SmbitaShadowBounds *);
extern void smbita_shadow_set_scope(const void *, const SmbitaShadowBounds *, unsigned);
extern u16 GXGetTexObjWidth(GXTexObj *);
extern u16 GXGetTexObjHeight(GXTexObj *);
extern u32 GXGetTexObjFmt(GXTexObj *);
extern void *GXGetTexObjData(GXTexObj *);
extern u8 GXGetTexObjWrapS(GXTexObj *);
extern u8 GXGetTexObjWrapT(GXTexObj *);
extern u8 GXGetTexObjMipMap(GXTexObj *);

static int smbita_shadow_tight_enabled(void) {
    return smbita_core0_feature(2u) ||
        (smbita_loaded_theme == 0x14 && smbita_core0_feature(SMBITA_CORE0_PARK_RECEIVERS));
}

static int shadow_border_zero(const u8 *pixels, unsigned w, unsigned h, unsigned fmt,
                              unsigned axis, unsigned last) {
    unsigned count = axis ? w : h;
    for (unsigned i = 0; i < count; ++i) {
        unsigned x = axis ? i : (last ? w - 1 : 0);
        unsigned y = axis ? (last ? h - 1 : 0) : i;
        unsigned block_h = fmt == 0 ? 8 : 4;
        unsigned index = ((y / block_h) * ((w + 7) / 8) + x / 8) * 32;
        unsigned offset = (y % block_h) * 8 + x % 8;
        if (fmt == 1) {
            if (pixels[index + offset]) return 0;
        } else if ((pixels[index + offset / 2] >> ((offset & 1) ? 0 : 4)) & 15) return 0;
    }
    return 1;
}

static void shadow_support_plane(SmbitaShadowBounds *out, const Mtx m, unsigned axis, unsigned last) {
    float *p = out->plane[out->count++];
    for (unsigned i = 0; i < 4; ++i) p[i] = last ? m[2][i] - m[axis][i] : m[axis][i];
}

static unsigned shadow_receiver_support(struct ShadowCastReq *req) {
    GXTexObj *obj = &req->tex.texObj;
    unsigned support = 0;
    const u8 *pixels = GXGetTexObjData(obj);
    unsigned fmt = GXGetTexObjFmt(obj);
    unsigned w = GXGetTexObjWidth(obj), h = GXGetTexObjHeight(obj);
    /* Linear clamp is exactly zero past a fully zero edge. A repeating or
     * mipmapped source and an unknown encoding cannot prove that support. */
    if (pixels && fmt <= 1 && w && h && w <= 256 && h <= 256 &&
        !GXGetTexObjMipMap(obj) && !GXGetTexObjWrapS(obj) && !GXGetTexObjWrapT(obj)) {
        for (unsigned axis = 0; axis < 2; ++axis)
            for (unsigned last = 0; last < 2; ++last)
                if (shadow_border_zero(pixels, w, h, fmt, axis, last))
                    support |= 1u << (axis * 2 + last);
    }
    if (req->tex.ramp < 4) {
        const u8 *data = s_rampTexData[req->tex.ramp];
        for (unsigned last = 0; last < 2; ++last)
            if (shadow_border_zero(data, 64, 4, 1, 0, last))
                support |= 1u << (4 + last);
    }
    return support;
}

static SmbitaShadowBounds shadow_receiver_bounds(unsigned support, const Mtx tex, const Mtx ramp) {
    SmbitaShadowBounds out = {0};
    for (unsigned i = 0; i < 4; ++i) out.q[i] = tex[2][i];
    for (; support; support &= support - 1u) {
        const unsigned i = (unsigned)__builtin_ctz(support);
        shadow_support_plane(&out, i < 4 ? tex : ramp, (i & 3) / 2, i & 1);
    }
    return out;
}
