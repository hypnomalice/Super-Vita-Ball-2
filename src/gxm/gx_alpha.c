#include "gx_alpha.h"

#include <string.h>

/* Conservative bounds in units of 1/256 for the normalized TEV alpha subset. */
typedef struct { int lo, hi; } AlphaRange;
enum { ALPHA_UNIT = 256, ALPHA_ROUNDING_MARGIN = 4 };
static const AlphaRange unknown = {-1, -1};
static const AlphaRange zero = {0, 0};
static const AlphaRange one = {ALPHA_UNIT, ALPHA_UNIT};
static const AlphaRange unit = {0, ALPHA_UNIT};

static AlphaRange constant_alpha(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    /* The renderer builds with fast-math, so inspect the IEEE bits directly
     * to reject NaNs, infinities and values outside the supported interval. */
    if ((bits & 0x7fffffffu) == 0) return zero;
    if (bits > 0x3f800000u) return unknown;
    float scaled = value * ALPHA_UNIT;
    int lo = (int)scaled;
    return (AlphaRange){lo, lo + (scaled > (float)lo)};
}

static AlphaRange texture_alpha(const int order[4], unsigned valid, unsigned bound, unsigned opaque,
                                const uint8_t minimum[8], unsigned *reasons) {
    int map = (int8_t)order[1], coord = (int8_t)order[0];
    if (map < 0 || map >= 8 || coord < 0 || coord >= 8 || !(valid & (1u << map)))
        return one; /* The fragment generator uses a constant white sample. */
    if (!(bound & (1u << map))) { *reasons |= SMBITA_ALPHA_TEXTURE_MISSING; return unknown; }
    unsigned swap = ((unsigned)order[3] ^ 228u) >> 6;
    if ((swap & 3u) != 3u) { *reasons |= SMBITA_ALPHA_TEXTURE_SWIZZLE; return unit; }
    if (opaque & (1u << map)) return one;
    if (!minimum) return unit;
    /* UNORM8 -> half and convex texture filtering preserve this deliberately
     * widened lower bound. 255 is exact; subtract one 1/256 unit otherwise. */
    if (minimum[map] == 255) return one;
    int lo=(int)minimum[map]-1;
    return (AlphaRange){lo > 0 ? lo : 0, ALPHA_UNIT};
}

static AlphaRange interpolate_and_add(AlphaRange a, AlphaRange b, AlphaRange c, AlphaRange d, int clamp) {
    if (a.lo < 0 || b.lo < 0 || c.lo < 0 || d.lo < 0) return unknown;
    /* A passthrough is exact and common for alpha preserved across colour-only TEV stages. */
    if (a.hi == 0 && b.hi == 0) return d;
    /* Arithmetic on fixed zero/one inputs is exact even at half precision. */
    if (a.lo == a.hi && b.lo == b.hi && c.lo == c.hi && d.lo == d.hi &&
        (a.lo == 0 || a.lo == ALPHA_UNIT) && (b.lo == 0 || b.lo == ALPHA_UNIT) &&
        (c.lo == 0 || c.lo == ALPHA_UNIT) && (d.lo == 0 || d.lo == ALPHA_UNIT)) {
        int value = d.lo + (a.lo * (ALPHA_UNIT - c.lo) + b.lo * c.lo) / ALPHA_UNIT;
        if (value > ALPHA_UNIT && !clamp) return unknown;
        if (value > ALPHA_UNIT) value = ALPHA_UNIT;
        return (AlphaRange){value, value};
    }
    int lo0 = a.lo * (ALPHA_UNIT - c.lo) + b.lo * c.lo;
    int lo1 = a.lo * (ALPHA_UNIT - c.hi) + b.lo * c.hi;
    int hi0 = a.hi * (ALPHA_UNIT - c.lo) + b.hi * c.lo;
    int hi1 = a.hi * (ALPHA_UNIT - c.hi) + b.hi * c.hi;
    /* Widen past the half-precision error of lerp and add before the next stage. */
    int lo = d.lo + (lo0 < lo1 ? lo0 : lo1) / ALPHA_UNIT - ALPHA_ROUNDING_MARGIN;
    int hi = d.hi + ((hi0 > hi1 ? hi0 : hi1) + ALPHA_UNIT - 1) / ALPHA_UNIT + ALPHA_ROUNDING_MARGIN;
    if (!clamp && (lo < 0 || hi > ALPHA_UNIT)) return unknown;
    if (lo < 0) lo = 0;
    if (lo > ALPHA_UNIT) lo = ALPHA_UNIT;
    if (hi > ALPHA_UNIT) hi = ALPHA_UNIT;
    return (AlphaRange){lo, hi};
}

static AlphaRange alpha_range(const GxDrawCall *draw, unsigned bound_textures, unsigned opaque_textures,
                              const uint8_t minimum[8], float vertex_alpha_floor,
                              int allow_independent, unsigned *reasons) {
    const GxDrawConsts *c = draw->dc;
    const GxTevConsts *t = draw->tc;
    if (t->misc[0] < 1 || t->misc[0] > 8) {
        *reasons |= SMBITA_ALPHA_TEV_UNSUPPORTED; return unknown;
    }
    const int indirect = t->misc[1] != 0;
    if (indirect) {
        *reasons |= SMBITA_ALPHA_INDIRECT;
        if (!allow_independent) return unknown;
    }

    AlphaRange raster=unknown;
    if(!t->chan[1][0]) {
        if(!t->chan[1][1]) raster=constant_alpha(t->mat[3]);
        else if(vertex_alpha_floor == 1.0f) raster=one;
        else {
            AlphaRange bound = constant_alpha(vertex_alpha_floor);
            if (bound.lo >= 0)
                raster = (AlphaRange){bound.lo > 0 ? bound.lo - 1 : 0, ALPHA_UNIT};
        }
    }
    AlphaRange inputs[8] = {
        constant_alpha(t->reg[0][3]), constant_alpha(t->reg[1][3]),
        constant_alpha(t->reg[2][3]), constant_alpha(t->reg[3][3]),
        unknown, unknown, unknown, zero
    };
    unsigned dest = 0;
    for (int i = 0; i < t->misc[0]; ++i) {
        const int *aop = t->aop[i], *ain = t->ain[i], *order = t->ord[i];
        dest = ((unsigned)aop[3] >> 1) & 3u;
        if (aop[0] || aop[1] || aop[2]) {
            *reasons |= SMBITA_ALPHA_OP_UNSUPPORTED;
            inputs[dest] = unknown;
            continue;
        }
        /* Only prove an indirect draw when every dependency of its final
         * alpha already has a bound without relying on any sampled alpha. */
        inputs[4] = indirect ? unknown :
            texture_alpha(order, (unsigned)c->tg2[1], bound_textures, opaque_textures, minimum, reasons);
        unsigned raster_swap = ((unsigned)(order[3] >> 8) ^ 228u) >> 6;
        inputs[5] = !order[2] ? zero : ((raster_swap & 3u) == 3u ? raster : unknown);
        for (unsigned j=0;j<4;++j) if ((ain[j]&7)==5 && inputs[5].lo<0)
            *reasons |= SMBITA_ALPHA_RASTER_UNKNOWN;
        inputs[6] = constant_alpha(t->konst[i][3]);
        inputs[dest] = interpolate_and_add(inputs[ain[0] & 7], inputs[ain[1] & 7],
                                           inputs[ain[2] & 7], inputs[ain[3] & 7], aop[3] & 1);
    }
    return inputs[dest];
}

unsigned smbita_gx_alpha_properties(const GxDrawCall *draw, unsigned bound_textures, unsigned opaque_textures) {
    const GxDrawConsts *c=draw->dc;
    if (!c->mode[0] || c->mode[1] || c->acmp[0]!=GX_GREATER || c->acmp[1]!=GX_LEQUAL ||
        c->acmp[2]!=0 || (c->acmp[3]&0xffff)!=0xff00) return 0;
    unsigned reasons=0;
    AlphaRange result=alpha_range(draw,bound_textures,opaque_textures,NULL,-1.0f,0,&reasons);
    /* Preserve the original proof as the audit reference. */
    unsigned properties = result.lo >= 2 ? SMBITA_GX_ALPHA_PASSES : 0u;
    if (result.lo == ALPHA_UNIT && result.hi == ALPHA_UNIT)
        properties |= SMBITA_GX_ALPHA_OPAQUE;
    return properties;
}

SmbitaTextureAlpha smbita_gx_texture_alpha(const uint32_t *rgba, size_t pixels) {
    SmbitaTextureAlpha p={255,1,1};
    if (!rgba || !pixels) return (SmbitaTextureAlpha){0,0,0};
    for (size_t i=0;i<pixels;++i) {
        unsigned a=rgba[i]>>24;
        if (a<p.min_alpha) p.min_alpha=(uint8_t)a;
        p.opaque &= a==255; p.one_bit &= a==0 || a==255;
    }
    return p;
}

bool smbita_gx_alpha_fast_test(const GxDrawConsts *c, unsigned *reference_slot) {
    /* Textured UI TEV and GX3D both apply this test to a clamped half alpha. */
    if ((c->mode[1] ? !c->mode[2] : !c->mode[0]) || c->acmp[2]!=0) return false;
    for (unsigned i=0;i<2;++i) {
        int compare=c->acmp[i], other=c->acmp[1-i];
        unsigned other_ref=((unsigned)c->acmp[3]>>(8*(1-i)))&255;
        if ((compare==GX_GREATER || compare==GX_GEQUAL) &&
            (other==GX_ALWAYS || (other==GX_LEQUAL && other_ref==255))) {
            if (reference_slot) *reference_slot=i;
            return true;
        }
    }
    return false;
}

float smbita_gx_alpha_threshold(const GxDrawConsts *c) {
    unsigned slot=0;
    if (!smbita_gx_alpha_fast_test(c,&slot)) return 2.0f;
    unsigned n=(((unsigned)c->acmp[3]>>(8*slot))&255)+(c->acmp[slot]==GX_GREATER);
    if (!n) return 0.0f;
    if (n>255) return 2.0f;
    /* ceil-to-half((n-0.5)/255): smallest half passing the original rounded
     * 8-bit comparison. All thresholds here are normal, positive half values. */
    float threshold=((float)n-0.5f)/255.0f;
    uint32_t bits; memcpy(&bits,&threshold,4);
    bits=(bits+8191u)&~8191u;
    memcpy(&threshold,&bits,4);
    return threshold;
}

unsigned smbita_gx_alpha_properties_min(const GxDrawCall *draw, unsigned bound, unsigned opaque,
                                      const uint8_t minimum[8], SmbitaAlphaProof *proof) {
    return smbita_gx_alpha_properties_vertices(draw,bound,opaque,minimum,0,proof);
}

static unsigned alpha_properties(const GxDrawCall *draw, unsigned bound, unsigned opaque,
                                 const uint8_t minimum[8], float vertex_alpha_floor, int allow_independent,
                                 SmbitaAlphaProof *proof) {
    SmbitaAlphaProof p={0,-1,-1};
    if (!smbita_gx_alpha_fast_test(draw->dc,NULL)) p.reasons=SMBITA_ALPHA_TEST_UNSUPPORTED;
    else {
        AlphaRange result=alpha_range(draw,bound,opaque,minimum,vertex_alpha_floor,allow_independent,&p.reasons);
        p.lo=result.lo; p.hi=result.hi;
    }
    unsigned properties=0;
    if (p.lo>=0 && (float)p.lo/ALPHA_UNIT>=smbita_gx_alpha_threshold(draw->dc))
        properties|=SMBITA_GX_ALPHA_PASSES;
    else p.reasons|=SMBITA_ALPHA_RANGE_LOW;
    if (p.lo==ALPHA_UNIT && p.hi==ALPHA_UNIT) properties|=SMBITA_GX_ALPHA_OPAQUE;
    if (proof) *proof=p;
    return properties;
}

unsigned smbita_gx_alpha_properties_vertices(const GxDrawCall *draw, unsigned bound, unsigned opaque,
                              const uint8_t minimum[8], int all_vertex_alpha_one, SmbitaAlphaProof *proof) {
    return alpha_properties(draw,bound,opaque,minimum,all_vertex_alpha_one ? 1.0f : -1.0f,0,proof);
}

unsigned smbita_gx_alpha_independent(const GxDrawCall *draw, float vertex_alpha_floor,
                                    SmbitaAlphaProof *proof) {
    if (!draw->tc->misc[1]) return 0;
    return alpha_properties(draw,0,0,NULL,vertex_alpha_floor,1,proof);
}

bool smbita_gx_alpha_blend_zero(const GxDrawConsts *c, int depth_update,
                              int blend_type, int src, int dst, int op) {
    unsigned slot;
    if (depth_update || blend_type!=GX_BM_BLEND || src!=GX_BL_SRCALPHA ||
        (dst!=GX_BL_INVSRCALPHA && dst!=GX_BL_ONE) || op!=0 ||
        !smbita_gx_alpha_fast_test(c,&slot)) return false;
    unsigned reference=((unsigned)c->acmp[3]>>(8*slot))&255;
    return (c->acmp[slot]==GX_GREATER && reference==0) ||
           (c->acmp[slot]==GX_GEQUAL && reference==1);
}

bool smbita_gx_alpha_test_redundant(const GxDrawCall *draw, unsigned bound_textures, unsigned opaque_textures) {
    return (smbita_gx_alpha_properties(draw, bound_textures, opaque_textures) & SMBITA_GX_ALPHA_PASSES) != 0;
}

bool smbita_gx_alpha_blend_white(const GxDrawConsts *c, int depth_update,
                               int blend_type, int src, int dst, int op) {
    unsigned slot;
    if (depth_update || blend_type!=GX_BM_BLEND || src!=GX_BL_ZERO ||
        dst!=GX_BL_SRCCLR || op!=0 || !smbita_gx_alpha_fast_test(c,&slot)) return false;
    unsigned reference=((unsigned)c->acmp[3]>>(8*slot))&255;
    return (c->acmp[slot]==GX_GREATER && reference==0) ||
           (c->acmp[slot]==GX_GEQUAL && reference==1);
}
