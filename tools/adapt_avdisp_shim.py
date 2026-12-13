#!/usr/bin/env python3
"""Optimize avdisp_shim display-list replay for Vita ARMv7 CPU.

1. Wraps parse_disp_list() with smbita_gx_dl_begin()/smbita_gx_dl_end() so
   consecutive strips/triangles/quads in the same shape batch into one GX flush.
2. Emits vertices directly into gx_core's vertex_buffer via smbita_gx_dl_alloc(),
   eliminating ~500k cross-TU calls and ~500k float divisions per frame.
3. Dedicated branchless inner loop for standard POS+NRM+TEX0 3D meshes.
"""
import argparse
from pathlib import Path


def adapt(source: str) -> str:
    old = '''static void parse_disp_list(const u8 *dl, u32 size, u32 vtxAttrs,
                            const struct DrawColor *col, int emitTex)
{
    const u8 *p = dl;
    const u8 *end = dl + size;
    int usePnMtx = (vtxAttrs & 1u) != 0;    /* GX_VA_PNMTXIDX present */
    const float *vm = s_gx_slot_mtx[0];     /* current per-vertex matrix */

    if (usePnMtx) {
        /* vertices get CPU-transformed into view space; draw the batches
         * with an identity modelview parked in scratch GX index 30 */
        static const Mtx s_id_mtx = {
            { 1.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f, 0.0f },
        };
        GXLoadPosMtxImm((void *)s_id_mtx, 30);
        GXLoadNrmMtxImm((void *)s_id_mtx, 30);  /* normals are CPU-rotated too */
        GXSetCurrentMtx(30);
    }

    while (p < end) {
        u8 op = *p++;
        u32 prim, fmt, count, v, bit;
        int s16fmt;

        if (op == 0)
            continue;               /* 32-byte alignment padding */
        prim = op & 0xF8;
        fmt = op & 0x07;
        if (prim < 0x80 || prim > 0xB8) {
            shim_trace("avdisp: bad GX opcode %02x in display list\\n", op);
            return;
        }
        if (p + 2 > end)
            return;
        count = rd_u16(p);
        p += 2;
        s16fmt = (fmt == 1);        /* GX_VTXFMT1 = compressed 16-bit */

        /* the backend takes the raw GC primitive opcode (0x80 quads,
         * 0x90 tris, 0x98 strip, 0xA0 fan, ...) as GXBegin's first arg */
        GXBegin((int)prim, (int)fmt, (u16)count);
        for (v = 0; v < count && p < end; v++) {
            for (bit = 0; bit <= 20; bit++) {
                if (!(vtxAttrs & (1u << bit)))
                    continue;
                if (bit == 0) {                     /* GX_VA_PNMTXIDX */
                    u32 slot = *p / 3;              /* GX mtx id -> slot */

                    if (slot < 10)
                        vm = s_gx_slot_mtx[slot];
                    p += 1;
                } else if (bit <= 8) {
                    p += 1;         /* TEXnMTXIDX: u8, ignored */
                } else if (bit == 9) {              /* GX_VA_POS */
                    float x, y, z;

                    if (s16fmt) {
                        x = rd_s16(p) * POS_S16_SCALE;
                        y = rd_s16(p + 2) * POS_S16_SCALE;
                        z = rd_s16(p + 4) * POS_S16_SCALE;
                        p += 6;
                    } else {
                        x = rd_f32(p);
                        y = rd_f32(p + 4);
                        z = rd_f32(p + 8);
                        p += 12;
                    }
                    if (usePnMtx) {                 /* -> view space */
                        float tx = vm[0] * x + vm[1] * y + vm[2]  * z + vm[3];
                        float ty = vm[4] * x + vm[5] * y + vm[6]  * z + vm[7];
                        float tz = vm[8] * x + vm[9] * y + vm[10] * z + vm[11];

                        x = tx;
                        y = ty;
                        z = tz;
                    }
                    GXPosition3f32(x, y, z);
                } else if (bit == 10) {             /* GX_VA_NRM */
                    float x, y, z;

                    if (s16fmt) {
                        x = rd_s16(p) * NRM_S16_SCALE;
                        y = rd_s16(p + 2) * NRM_S16_SCALE;
                        z = rd_s16(p + 4) * NRM_S16_SCALE;
                        p += 6;
                    } else {
                        x = rd_f32(p);
                        y = rd_f32(p + 4);
                        z = rd_f32(p + 8);
                        p += 12;
                    }
                    if (usePnMtx) {                 /* rotate by slot mtx */
                        float tx = vm[0] * x + vm[1] * y + vm[2]  * z;
                        float ty = vm[4] * x + vm[5] * y + vm[6]  * z;
                        float tz = vm[8] * x + vm[9] * y + vm[10] * z;

                        x = tx;
                        y = ty;
                        z = tz;
                    }
                    GXNormal3f32(x, y, z);
                } else if (bit == 11) {             /* GX_VA_CLR0, RGBA8 */
                    emit_color(p[0], p[1], p[2], p[3]);
                    p += 4;
                } else if (bit == 12) {             /* GX_VA_CLR1: unused */
                    p += 4;
                } else {                            /* GX_VA_TEX0..TEX7 */
                    float s, t;
                    /* VTXFMT1 compresses TEX0-2 only (gxsync.c) */
                    int tex16 = s16fmt && bit <= 15;

                    if (tex16) {
                        s = rd_s16(p) * TEX_S16_SCALE;
                        t = rd_s16(p + 2) * TEX_S16_SCALE;
                        p += 4;
                    } else {
                        s = rd_f32(p);
                        t = rd_f32(p + 4);
                        p += 8;
                    }
                    if (bit == 13 && emitTex)
                        GXTexCoord2f32(s, t);
                    else if (s_multi_tc && emitTex && bit <= 15)
                        gx_texcoord_n2f32((int)bit - 13, s, t);   /* TEX1/TEX2 */
                }
            }
            if (!col->useVtxColor)
                emit_color(col->r, col->g, col->b, col->a);
        }
        GXEnd();
    }

    if (usePnMtx)
        GXSetCurrentMtx(0);     /* back to the base matrix for other draws */
}'''

    new = '''#include <stdlib.h>
#include <stdint.h>
extern void smbita_gx_dl_begin(void);
extern void smbita_gx_dl_end(void);
extern int smbita_gx_dl_capture(int *out_prim, int *out_has_tc, const float **out_verts);
extern void smbita_gx_dl_watch(void (*capture)(int, int, const float *, unsigned));
extern void smbita_gx_dl_probe(unsigned *, unsigned *, int *);
extern int smbita_gx_dl_replay(int prim, int has_tc, const float *verts, int nverts);
extern float *smbita_gx_dl_alloc(int count, int has_tc, int *out_dup);
extern void *smbita_gxm_alloc_static_vbo(size_t bytes) __attribute__((weak));
extern unsigned smbita_gxm_static_vbo_generation(void) __attribute__((weak));
extern void smbita_gxm_static_bounds(const void *, const float *, unsigned) __attribute__((weak));
extern uint64_t g_smbita_prof_dl_us;
extern uint64_t g_smbita_prof_tev_us;
extern int g_smbita_prof_sample;
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif

#define SMBITA_DL_CACHE_SLOTS 4096u
#define SMBITA_DL_CACHE_WAYS 8u
#define SMBITA_DL_CACHE_MAX_BYTES (12u * 1024u * 1024u)
#define SMBITA_DL_CHUNKS 8u
#define SMBITA_DL_MAX_VERTICES 65536u
typedef struct {
    uintptr_t dl_addr;
    u32 size, attrs, color, flags, fp, owner_serial, join_serial;
} SmbitaDlKey;
typedef struct {
    u32 first, vertices;
    u8 prim, has_tc;
} SmbitaDlChunk;
typedef struct {
    SmbitaDlKey key;
    float *verts;
    u32 vertices, count;
    SmbitaDlChunk chunk[SMBITA_DL_CHUNKS];
} SmbitaDlCacheEntry;
static SmbitaDlCacheEntry s_dl_cache[SMBITA_DL_CACHE_SLOTS];
static size_t s_dl_cache_bytes = 0;
static unsigned s_dl_gpu_generation;
#ifdef __vita__
extern void smbita_gx_dl_warm(int active);
static unsigned s_dl_warm_remaining, s_dl_warm_stored;
static int s_dl_warming;
#endif
static struct {
    float *verts;
    size_t capacity;
    u32 vertices, count;
    int failed;
    SmbitaDlChunk chunk[SMBITA_DL_CHUNKS];
} s_dl_staging;

static u32 smbita_dl_fp(const u8 *dl, u32 size)
{
    u32 h = 2166136261u ^ size;
    if (size >= 4u) {
        u32 w0, w1, w2;
        memcpy(&w0, dl, 4u);
        memcpy(&w1, dl + ((size - 4u) >> 1), 4u);
        memcpy(&w2, dl + size - 4u, 4u);
        h = (h ^ w0) * 16777619u;
        h = (h ^ w1) * 16777619u;
        h = (h ^ w2) * 16777619u;
    } else {
        for (u32 i = 0; i < size; i++) h = (h ^ dl[i]) * 16777619u;
    }
    return h;
}

static int smbita_dl_key_equal(const SmbitaDlKey *a, const SmbitaDlKey *b)
{
    return a->dl_addr == b->dl_addr && a->size == b->size && a->attrs == b->attrs &&
        a->color == b->color && a->flags == b->flags && a->fp == b->fp &&
        a->owner_serial == b->owner_serial && a->join_serial == b->join_serial;
}

static void smbita_dl_stage_chunk(int prim, int has_tc, const float *verts, unsigned count)
{
    if (s_dl_staging.failed) return;
    const size_t bytes = (size_t)(s_dl_staging.vertices + count) * 64u;
    if (s_dl_staging.count == SMBITA_DL_CHUNKS || count > SMBITA_DL_MAX_VERTICES ||
        bytes > SMBITA_DL_CACHE_MAX_BYTES) {
        s_dl_staging.failed = 1;
        return;
    }
    if (bytes > s_dl_staging.capacity) {
        size_t capacity = s_dl_staging.capacity * 2u;
        if (capacity < bytes || capacity > SMBITA_DL_CACHE_MAX_BYTES) capacity = bytes;
        float *buffer = realloc(s_dl_staging.verts, capacity);
        if (!buffer) {
            s_dl_staging.failed = 1;
            return;
        }
        s_dl_staging.verts = buffer;
        s_dl_staging.capacity = capacity;
    }
    const u32 first = s_dl_staging.vertices;
    memcpy(s_dl_staging.verts + first * 16u, verts, (size_t)count * 64u);
    s_dl_staging.chunk[s_dl_staging.count++] = (SmbitaDlChunk){first, count, (u8)prim, (u8)has_tc};
    s_dl_staging.vertices += count;
}

static int smbita_dl_cache_store(u32 idx, const SmbitaDlKey *key, const float *verts,
                                  u32 vertices, const SmbitaDlChunk *chunks, unsigned count)
{
    SmbitaDlCacheEntry *e = &s_dl_cache[idx];
    const int use_gpu_vbo = (smbita_gxm_alloc_static_vbo != NULL);
    const size_t nbytes = (size_t)vertices * 64u;
#ifdef __vita__
    if (s_dl_warming && nbytes > s_dl_warm_remaining) return 0;
#endif
    if (!use_gpu_vbo && e->verts) {
        free(e->verts);
        s_dl_cache_bytes -= (size_t)e->vertices * 64u;
        memset(e, 0, sizeof *e);
    }
    if (!use_gpu_vbo && s_dl_cache_bytes + nbytes > SMBITA_DL_CACHE_MAX_BYTES) {
        u32 i;
        for (i = 0; i < SMBITA_DL_CACHE_SLOTS; i++) {
            free(s_dl_cache[i].verts);
            memset(&s_dl_cache[i], 0, sizeof s_dl_cache[i]);
        }
        s_dl_cache_bytes = 0;
    }
    float *copy = use_gpu_vbo ? (float *)smbita_gxm_alloc_static_vbo(nbytes) : (float *)malloc(nbytes);
    if (!copy) return 0;
    memcpy(copy, verts, nbytes);
    if (use_gpu_vbo && smbita_gxm_static_bounds) {
        for (unsigned i = 0; i < count; ++i) {
            const u32 first = chunks[i].first * 16u;
            smbita_gxm_static_bounds(copy + first, verts + first, chunks[i].vertices);
        }
    }
    e->key = *key;
    e->vertices = vertices;
    e->count = count;
    memcpy(e->chunk, chunks, count * sizeof *chunks);
    e->verts = copy;
#ifdef __vita__
    if (s_dl_warming) {
        s_dl_warm_remaining -= nbytes;
        ++s_dl_warm_stored;
    }
#endif
    if (!use_gpu_vbo) s_dl_cache_bytes += nbytes;
    return 1;
}

static void parse_disp_list(const struct GMAModel *model, const u8 *dl, u32 size, u32 vtxAttrs,
                            const struct DrawColor *col, int emitTex)
{
    const u8 *p = dl;
    const u8 *end = dl + size;
    const int usePnMtx = (vtxAttrs & 1u) != 0;
    const float *vm = s_gx_slot_mtx[0];
    const u32 texMtxSkip = (u32)__builtin_popcount(vtxAttrs & 0x1FEu);
    const int hasPos = (vtxAttrs & (1u << 9)) != 0;
    const int hasNrm = (vtxAttrs & (1u << 10)) != 0;
    const int hasClr0 = (vtxAttrs & (1u << 11)) != 0;
    const int hasClr1 = (vtxAttrs & (1u << 12)) != 0;
    const int hasTex0 = (vtxAttrs & (1u << 13)) != 0;
    const u32 highTexMask = vtxAttrs & (0xFEu << 13);
    const float inv255 = 1.0f / 255.0f;
    const u8 mr = s_post_in_tev ? col->r : post_color_u8((float)col->r, 0);
    const u8 mg = s_post_in_tev ? col->g : post_color_u8((float)col->g, 1);
    const u8 mb = s_post_in_tev ? col->b : post_color_u8((float)col->b, 2);
    const u8 ma = s_post_in_tev ? col->a : post_color_u8((float)col->a, 3);
    const float defR = col->useVtxColor ? 1.0f : (mr * inv255);
    const float defG = col->useVtxColor ? 1.0f : (mg * inv255);
    const float defB = col->useVtxColor ? 1.0f : (mb * inv255);
    const float defA = col->useVtxColor ? 1.0f : (ma * inv255);
    const int fastPosNrmTex = (!usePnMtx && !texMtxSkip && hasPos && hasNrm &&
                               !hasClr0 && !hasClr1 && hasTex0 && !highTexMask && !col->useVtxColor);
    const unsigned owner = smbita_scene_model_serial(model);
    const int joined = (uintptr_t)dl - (uintptr_t)s_join_lists < sizeof s_join_lists;
    const int expanded = owner || joined;
    int identity_color = 1;
    if (col->useVtxColor && !s_post_in_tev) {
        for (unsigned c = 0; c < 4; ++c)
            identity_color &= s_postMult[c] == 1.0f && s_postAdd[c] == 0.0f;
    }
    const int cacheable = !usePnMtx && size >= 3u && size <= (expanded ? 786432u : 65536u) &&
        (!col->useVtxColor || s_post_in_tev || (expanded && identity_color));
    SmbitaDlKey key = {0};
    u32 c_idx = SMBITA_DL_CACHE_SLOTS;
#ifdef __vita__
    const int audit = smbita_dl_audit_sample();
    unsigned reasons = 0, pn_slot = 0, pn_used = 0;
    if (audit) {
        if (usePnMtx) reasons |= 1u << DL_PN;
        if (size > (expanded ? 786432u : 65536u)) reasons |= 1u << DL_BYTES;
        if (col->useVtxColor && !s_post_in_tev) {
            reasons |= 1u << DL_VERTEX_COLOR;
            if (!identity_color) reasons |= 1u << DL_COLOR_NONIDENTITY;
        }
    }
#endif

    if (cacheable) {
#ifdef __vita__
        uint64_t _dl_ht0 = g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
#endif
        key.dl_addr = (uintptr_t)dl;
        key.size = size;
        key.attrs = vtxAttrs;
        key.color = col->useVtxColor ? 0xFFFFFFFFu : (((u32)mr << 24) | ((u32)mg << 16) | ((u32)mb << 8) | (u32)ma);
        key.flags = (emitTex ? 1u : 0u) | (s_multi_tc ? 2u : 0u) | (col->useVtxColor ? 4u : 0u);
        key.owner_serial = owner;
        key.join_serial = joined ? s_join_generation : 0;
        key.fp = smbita_dl_fp(dl, size);
        u32 hash = (u32)((uintptr_t)dl >> 3) ^ (size * 2654435761u) ^ (key.color * 40503u) ^ (key.flags * 131u);
        hash ^= hash >> 16;
        u32 bucket = hash & (SMBITA_DL_CACHE_SLOTS - 1u);
        u32 ways = 1;
        if (smbita_gxm_static_vbo_generation) {
            unsigned generation = smbita_gxm_static_vbo_generation();
            if (generation != s_dl_gpu_generation) {
                memset(s_dl_cache, 0, sizeof s_dl_cache);
                s_dl_gpu_generation = generation;
            }
            ways = SMBITA_DL_CACHE_WAYS;
            bucket &= ~(ways - 1u);
        } else {
            c_idx = bucket;
        }
        for (u32 i = bucket; i < bucket + ways; ++i) {
            SmbitaDlCacheEntry *ce = &s_dl_cache[i];
            const int stale_owner = ce->key.dl_addr == key.dl_addr &&
                ((owner && ce->key.owner_serial != owner) ||
                (joined && ce->key.join_serial != key.join_serial));
            if (!ce->verts || stale_owner) {
                if (c_idx == SMBITA_DL_CACHE_SLOTS) c_idx = i;
                continue;
            }
            if (!smbita_dl_key_equal(&ce->key, &key)) continue;
#ifdef __vita__
            if (s_dl_warming) return;
            if (g_smbita_prof_sample) g_smbita_prof_dl_us += sceKernelGetSystemTimeWide() - _dl_ht0;
#endif
            unsigned n = 0;
            for (; n < ce->count; ++n) {
                const SmbitaDlChunk *chunk = &ce->chunk[n];
                if (!smbita_gx_dl_replay(chunk->prim, chunk->has_tc,
                        ce->verts + chunk->first * 16u, (int)chunk->vertices)) break;
            }
            if (n) return;
            break;
        }
    }

#ifdef __vita__
    if (s_dl_warming && c_idx == SMBITA_DL_CACHE_SLOTS) return;
#endif
    if (usePnMtx) {
        static const Mtx s_id_mtx = {
            { 1.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f, 0.0f },
        };
        GXLoadPosMtxImm((void *)s_id_mtx, 30);
        GXLoadNrmMtxImm((void *)s_id_mtx, 30);
        GXSetCurrentMtx(30);
    }

    smbita_gx_dl_begin();
    if (expanded && c_idx < SMBITA_DL_CACHE_SLOTS) smbita_gx_dl_watch(smbita_dl_stage_chunk);
#ifdef __vita__
    uint64_t _dl_t0 = g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
#endif
    int valid = 1;
    while (p < end) {
        u8 op = *p++;
        u32 prim, fmt, count, v;
        int s16fmt;

        if (op == 0)
            continue;
        prim = op & 0xF8;
        fmt = op & 0x07;
        if (prim < 0x80 || prim > 0xB8) {
            shim_trace("avdisp: bad GX opcode %02x in display list\\n", op);
            valid = 0;
            break;
        }
        if (end - p < 2) {
            valid = 0;
            break;
        }
        count = rd_u16(p);
        p += 2;
        s16fmt = (fmt == 1);

        u32 vbytes = (usePnMtx ? 1u : 0u) + texMtxSkip +
                     (hasPos ? (s16fmt ? 6u : 12u) : 0u) +
                     (hasNrm ? (s16fmt ? 6u : 12u) : 0u) +
                     (hasClr0 ? 4u : 0u) + (hasClr1 ? 4u : 0u) +
                     (hasTex0 ? (s16fmt ? 4u : 8u) : 0u);
        if (highTexMask) {
            u32 b;
            for (b = 14; b <= 20; b++)
                if (highTexMask & (1u << b))
                    vbytes += (s16fmt && b <= 15) ? 4u : 8u;
        }
        if (count && (!vbytes || count > (size_t)(end - p) / vbytes)) {
            valid = 0;
            break;
        }
        GXBegin((int)prim, (int)fmt, (u16)count);
        int dup = 0;
#ifdef __vita__
        if (audit && usePnMtx && vbytes && count <= (size_t)(end - p) / vbytes) {
            for (unsigned v = 0; v < count; ++v) {
                unsigned slot = p[v * vbytes] / 3u;
                if (slot < 10) pn_slot = slot;
                pn_used |= 1u << pn_slot;
            }
        }
#endif
        float *vbuf = (hasPos && p + count * vbytes <= end)
                      ? smbita_gx_dl_alloc((int)count, emitTex && hasTex0, &dup)
                      : NULL;
#ifdef __vita__
        if (smbita_core0_audit && &smbita_lava_wave_active && smbita_lava_wave_active)
            smbita_lava_audit_decode(vbuf ? LAVA_VERT_LIST_BULK : LAVA_VERT_LIST_SCALAR, count);
#endif
        if (vbuf) {
            float *dst = vbuf;
            if (fastPosNrmTex && s16fmt) {
                for (v = 0; v < count; v++, dst += 16, p += 16) {
                    dst[0] = rd_s16(p) * POS_S16_SCALE;
                    dst[1] = rd_s16(p + 2) * POS_S16_SCALE;
                    dst[2] = rd_s16(p + 4) * POS_S16_SCALE;
                    dst[3] = rd_s16(p + 6) * NRM_S16_SCALE;
                    dst[4] = rd_s16(p + 8) * NRM_S16_SCALE;
                    dst[5] = rd_s16(p + 10) * NRM_S16_SCALE;
                    dst[6] = defR; dst[7] = defG; dst[8] = defB; dst[9] = defA;
                    if (emitTex) {
                        dst[10] = rd_s16(p + 12) * TEX_S16_SCALE;
                        dst[11] = rd_s16(p + 14) * TEX_S16_SCALE;
                    } else {
                        dst[10] = -1.0f; dst[11] = -1.0f;
                    }
                    dst[12] = 0.0f; dst[13] = 0.0f; dst[14] = 0.0f; dst[15] = 0.0f;
                }
            } else if (fastPosNrmTex) {
                for (v = 0; v < count; v++, dst += 16, p += 32) {
                    dst[0] = rd_f32(p);
                    dst[1] = rd_f32(p + 4);
                    dst[2] = rd_f32(p + 8);
                    dst[3] = rd_f32(p + 12);
                    dst[4] = rd_f32(p + 16);
                    dst[5] = rd_f32(p + 20);
                    dst[6] = defR; dst[7] = defG; dst[8] = defB; dst[9] = defA;
                    if (emitTex) {
                        dst[10] = rd_f32(p + 24);
                        dst[11] = rd_f32(p + 28);
                    } else {
                        dst[10] = -1.0f; dst[11] = -1.0f;
                    }
                    dst[12] = 0.0f; dst[13] = 0.0f; dst[14] = 0.0f; dst[15] = 0.0f;
                }
            } else {
                for (v = 0; v < count; v++, dst += 16) {
                    if (usePnMtx) {
                        u32 slot = *p / 3;
                        if (slot < 10) vm = s_gx_slot_mtx[slot];
                        p += 1;
                    }
                    p += texMtxSkip;
                    float x, y, z;
                    if (s16fmt) {
                        x = rd_s16(p) * POS_S16_SCALE;
                        y = rd_s16(p + 2) * POS_S16_SCALE;
                        z = rd_s16(p + 4) * POS_S16_SCALE;
                        p += 6;
                    } else {
                        x = rd_f32(p); y = rd_f32(p + 4); z = rd_f32(p + 8);
                        p += 12;
                    }
                    if (usePnMtx) {
                        float tx = vm[0] * x + vm[1] * y + vm[2]  * z + vm[3];
                        float ty = vm[4] * x + vm[5] * y + vm[6]  * z + vm[7];
                        float tz = vm[8] * x + vm[9] * y + vm[10] * z + vm[11];
                        x = tx; y = ty; z = tz;
                    }
                    dst[0] = x; dst[1] = y; dst[2] = z;
                    if (hasNrm) {
                        if (s16fmt) {
                            x = rd_s16(p) * NRM_S16_SCALE;
                            y = rd_s16(p + 2) * NRM_S16_SCALE;
                            z = rd_s16(p + 4) * NRM_S16_SCALE;
                            p += 6;
                        } else {
                            x = rd_f32(p); y = rd_f32(p + 4); z = rd_f32(p + 8);
                            p += 12;
                        }
                        if (usePnMtx) {
                            float tx = vm[0] * x + vm[1] * y + vm[2]  * z;
                            float ty = vm[4] * x + vm[5] * y + vm[6]  * z;
                            float tz = vm[8] * x + vm[9] * y + vm[10] * z;
                            x = tx; y = ty; z = tz;
                        }
                        dst[3] = x; dst[4] = y; dst[5] = z;
                    } else {
                        dst[3] = 0.0f; dst[4] = 0.0f; dst[5] = 1.0f;
                    }
                    if (hasClr0) {
                        if (col->useVtxColor) {
                            if (s_post_in_tev) {
                                dst[6] = p[0] * inv255; dst[7] = p[1] * inv255;
                                dst[8] = p[2] * inv255; dst[9] = p[3] * inv255;
                            } else {
                                dst[6] = post_color_u8((float)p[0], 0) * inv255;
                                dst[7] = post_color_u8((float)p[1], 1) * inv255;
                                dst[8] = post_color_u8((float)p[2], 2) * inv255;
                                dst[9] = post_color_u8((float)p[3], 3) * inv255;
                            }
                        } else {
                            dst[6] = defR; dst[7] = defG; dst[8] = defB; dst[9] = defA;
                        }
                        p += 4;
                    } else {
                        dst[6] = defR; dst[7] = defG; dst[8] = defB; dst[9] = defA;
                    }
                    if (hasClr1) p += 4;
                    dst[10] = -1.0f; dst[11] = -1.0f;
                    dst[12] = 0.0f; dst[13] = 0.0f; dst[14] = 0.0f; dst[15] = 0.0f;
                    if (hasTex0) {
                        float s, t;
                        if (s16fmt) {
                            s = rd_s16(p) * TEX_S16_SCALE;
                            t = rd_s16(p + 2) * TEX_S16_SCALE;
                            p += 4;
                        } else {
                            s = rd_f32(p); t = rd_f32(p + 4);
                            p += 8;
                        }
                        if (emitTex) { dst[10] = s; dst[11] = t; }
                    }
                    if (highTexMask) {
                        u32 bit;
                        for (bit = 14; bit <= 20; bit++) {
                            float s, t;
                            if (!(highTexMask & (1u << bit))) continue;
                            if (s16fmt && bit <= 15) {
                                s = rd_s16(p) * TEX_S16_SCALE;
                                t = rd_s16(p + 2) * TEX_S16_SCALE;
                                p += 4;
                            } else {
                                s = rd_f32(p); t = rd_f32(p + 4);
                                p += 8;
                            }
                            if (s_multi_tc && emitTex && bit <= 15) {
                                int off = 10 + ((int)bit - 13) * 2;
                                dst[off] = s; dst[off + 1] = t;
                            }
                        }
                    }
                }
            }
            if (dup)
                memcpy(vbuf - 16, vbuf, 16 * sizeof(float));
        } else {
            for (v = 0; v < count && p < end; v++) {
                u32 bit;
                for (bit = 0; bit <= 20; bit++) {
                    if (!(vtxAttrs & (1u << bit))) continue;
                    if (bit == 0) {
                        u32 slot = *p / 3;
                        if (slot < 10) vm = s_gx_slot_mtx[slot];
                        p += 1;
                    } else if (bit <= 8) {
                        p += 1;
                    } else if (bit == 9) {
                        float x, y, z;
                        if (s16fmt) { x = rd_s16(p) * POS_S16_SCALE; y = rd_s16(p + 2) * POS_S16_SCALE; z = rd_s16(p + 4) * POS_S16_SCALE; p += 6; }
                        else { x = rd_f32(p); y = rd_f32(p + 4); z = rd_f32(p + 8); p += 12; }
                        if (usePnMtx) {
                            float tx = vm[0]*x + vm[1]*y + vm[2]*z + vm[3];
                            float ty = vm[4]*x + vm[5]*y + vm[6]*z + vm[7];
                            float tz = vm[8]*x + vm[9]*y + vm[10]*z + vm[11];
                            x = tx; y = ty; z = tz;
                        }
                        GXPosition3f32(x, y, z);
                    } else if (bit == 10) {
                        float x, y, z;
                        if (s16fmt) { x = rd_s16(p) * NRM_S16_SCALE; y = rd_s16(p + 2) * NRM_S16_SCALE; z = rd_s16(p + 4) * NRM_S16_SCALE; p += 6; }
                        else { x = rd_f32(p); y = rd_f32(p + 4); z = rd_f32(p + 8); p += 12; }
                        if (usePnMtx) {
                            float tx = vm[0]*x + vm[1]*y + vm[2]*z;
                            float ty = vm[4]*x + vm[5]*y + vm[6]*z;
                            float tz = vm[8]*x + vm[9]*y + vm[10]*z;
                            x = tx; y = ty; z = tz;
                        }
                        GXNormal3f32(x, y, z);
                    } else if (bit == 11) {
                        emit_color(p[0], p[1], p[2], p[3]); p += 4;
                    } else if (bit == 12) {
                        p += 4;
                    } else {
                        float s, t;
                        if (s16fmt && bit <= 15) { s = rd_s16(p) * TEX_S16_SCALE; t = rd_s16(p + 2) * TEX_S16_SCALE; p += 4; }
                        else { s = rd_f32(p); t = rd_f32(p + 4); p += 8; }
                        if (bit == 13 && emitTex) GXTexCoord2f32(s, t);
                        else if (s_multi_tc && emitTex && bit <= 15) gx_texcoord_n2f32((int)bit - 13, s, t);
                    }
                }
                if (!col->useVtxColor) emit_color(col->r, col->g, col->b, col->a);
            }
        }
        GXEnd();
    }
#ifdef __vita__
    if (g_smbita_prof_sample) g_smbita_prof_dl_us += sceKernelGetSystemTimeWide() - _dl_t0;
#endif
    int stored = 0, attempted = 0;
    if (valid && c_idx < SMBITA_DL_CACHE_SLOTS && !s_dl_staging.failed) {
        int cprim = 0, chas_tc = 0;
        const float *cverts = NULL;
        int cnverts = smbita_gx_dl_capture(&cprim, &chas_tc, &cverts);
        if (s_dl_staging.count) {
            if (cnverts > 0) smbita_dl_stage_chunk(cprim, chas_tc, cverts, (unsigned)cnverts);
            if (!s_dl_staging.failed) {
                attempted = 1;
                stored = smbita_dl_cache_store(c_idx, &key, s_dl_staging.verts,
                    s_dl_staging.vertices, s_dl_staging.chunk, s_dl_staging.count);
            }
        } else if (cnverts > 0 && (unsigned)cnverts <= (expanded ? SMBITA_DL_MAX_VERTICES : 16384u) && cverts) {
            unsigned vertices, chunks;
            int flushed;
            smbita_gx_dl_probe(&vertices, &chunks, &flushed);
            if (!flushed) {
                const SmbitaDlChunk chunk = {0, (unsigned)cnverts, (u8)cprim, (u8)chas_tc};
                attempted = 1;
                stored = smbita_dl_cache_store(c_idx, &key, cverts, (unsigned)cnverts, &chunk, 1);
            }
        }
    }
#ifdef __vita__
    if (audit) {
        static const float identity[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
        for (unsigned slot = 0; slot < 10; ++slot) {
            if ((pn_used & (1u << slot)) && memcmp(s_gx_slot_mtx[slot], identity, sizeof identity))
                reasons |= 1u << DL_PN_VARIABLE;
        }
        unsigned vertices, chunks;
        int flushed;
        smbita_gx_dl_probe(&vertices, &chunks, &flushed);
        if (flushed) reasons |= 1u << DL_FLUSHED;
        if ((!expanded && vertices > 16384u) || s_dl_staging.failed) reasons |= 1u << DL_VERTICES;
        if (cacheable && c_idx == SMBITA_DL_CACHE_SLOTS) reasons |= 1u << DL_BUCKET;
        if (attempted && !stored) reasons |= 1u << DL_POOL;
        if (!valid) reasons |= 1u << DL_OTHER;
        if (!vertices) reasons |= 1u << DL_EMPTY;
        if (stored) reasons |= 1u << DL_COLD;
        smbita_dl_audit_miss(reasons ? reasons : 1u << DL_OTHER, vertices, chunks);
    }
#else
    (void)stored;
    (void)attempted;
#endif
    if (s_dl_staging.verts || s_dl_staging.failed) {
        free(s_dl_staging.verts);
        memset(&s_dl_staging, 0, sizeof s_dl_staging);
    }
    smbita_gx_dl_end();

    if (usePnMtx)
        GXSetCurrentMtx(0);
}'''

    new += r'''

#ifdef __vita__
static void smbita_warm_list(const struct GMAModel *model, const u8 *list, u32 bytes,
                             u32 attrs, const struct DrawColor *color, int tex,
                             unsigned *input_budget) {
    if (!bytes || bytes > *input_budget || !s_dl_warm_remaining) return;
    *input_budget -= bytes;
    parse_disp_list(model, list, bytes, attrs, color, tex);
}

/* Warm the ordinary material's geometry without running material callbacks,
 * issuing draws, or walking animation state. Runtime-specific variants keep
 * their original cache keys and still have the regular fallback. */
unsigned smbita_avdisp_warm_archive(const struct GMA *gma, unsigned gpu_bytes, unsigned input_bytes) {
    if (!gma || !smbita_gxm_alloc_static_vbo || !smbita_gxm_static_vbo_generation) return 0;
    unsigned input_budget = input_bytes;
    const int old_post = s_post_in_tev, old_multi = s_multi_tc;
    s_post_in_tev = 1;
    s_dl_warm_remaining = gpu_bytes;
    s_dl_warm_stored = 0;
    s_dl_warming = 1;
    smbita_gx_dl_warm(1);
    for (unsigned i = 0; i < gma->numModels && input_budget && s_dl_warm_remaining; ++i) {
        struct GMAModel *model = gma->modelEntries[i].model;
        if (!model || (model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE))) continue;
        struct GMAShape *shape = (struct GMAShape *)((u8 *)model + model->headerSize);
        for (unsigned j = 0; j < (unsigned)model->opaqueShapeCount + model->translucentShapeCount;
             ++j, shape = next_shape(shape)) {
            if (shape->vtxAttrs & 1u) continue;
            const int tex = !(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) && shape->tevLayerCount;
            s_multi_tc = tex && shape->tevLayerCount > 1 &&
                shape->tevLayerIdxs[0] < model->tevLayerCount && shape->tevLayerIdxs[1] < model->tevLayerCount;
            const struct DrawColor color = {
                .useVtxColor = (shape->vtxAttrs & (1u << 11)) != 0,
                .r = shape->materialColor.r, .g = shape->materialColor.g,
                .b = shape->materialColor.b, .a = shape->alpha,
            };
            const u8 *list = (const u8 *)shape + 0x60;
            for (unsigned k = 0; k < 2; ++k) {
                if (!(shape->dispListFlags & (1u << k))) continue;
                smbita_warm_list(model, list, shape->dispListSizes[k], shape->vtxAttrs,
                                 &color, tex, &input_budget);
                list += shape->dispListSizes[k];
            }
            if (shape->dispListFlags & 0xCu) {
                const struct GMAExtraDispLists *extra = (const void *)list;
                list += 0x20;
                for (unsigned k = 0; k < 2; ++k) {
                    if (shape->dispListFlags & (4u << k))
                        smbita_warm_list(model, list, extra->dispListSizes[k], shape->vtxAttrs,
                                         &color, tex, &input_budget);
                    list += extra->dispListSizes[k];
                }
            }
        }
    }
    smbita_gx_dl_warm(0);
    s_dl_warming = 0;
    s_post_in_tev = old_post;
    s_multi_tc = old_multi;
    return s_dl_warm_stored;
}
#endif
'''

    if old not in source:
        raise ValueError('Review avdisp_shim parse_disp_list layout')
    source = source.replace(old, adapt_wave_vertices(new), 1)
    for name in ('dl', 'xdl'):
        call = f'parse_disp_list({name},'
        if source.count(call) != 2:
            raise ValueError('Review avdisp display-list owner calls')
        source = source.replace(call, f'parse_disp_list(model, {name},')
    boundary = 'extern void gx_ui_tev_disable(void);\n        gx_ui_tev_disable();'
    if source.count(boundary) != 1:
        raise ValueError('Review avdisp material mode boundary')
    source = source.replace(boundary,
        '''extern void smbita_gx_material_begin(void);
        extern void gx_ui_tev_disable(void);
        /* Fully specified ordinary materials overwrite the stage-0/channel
         * defaults which gx_ui_tev_disable would immediately tear down.
         * Partial/unknown materials and callbacks retain the original reset. */
        int complete = s_avdisp_flag_320 == 0;
        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
            const struct GMATevLayer *layers = (const struct GMATevLayer *)((u8 *)model + 0x40);
            if (!shape->tevLayerCount) complete = 0;
            for (unsigned i = 0; complete && i < shape->tevLayerCount && i < 3; ++i) {
                if (shape->tevLayerIdxs[i] >= model->tevLayerCount) { complete = 0; break; }
                const struct GMATevLayer *layer = layers + shape->tevLayerIdxs[i];
                if ((layer->flags & (TEV_LAYER_ALPHA_BLEND | TEV_LAYER_TYPE3 |
                        TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2)) ||
                    (layer->blendMode[3] & 15) > 4 || (layer->blendMode[3] >> 4) > 5)
                    complete = 0;
            }
        }
        if (complete) smbita_gx_material_begin();
        else gx_ui_tev_disable();''', 1)
    old_tev = '    build_tev_material(model, shape);'
    new_tev = '''#ifdef __vita__
    {
        uint64_t _tv_t0 = g_smbita_prof_sample ? sceKernelGetSystemTimeWide() : 0;
        build_tev_material(model, shape);
        if (g_smbita_prof_sample) g_smbita_prof_tev_us += sceKernelGetSystemTimeWide() - _tv_t0;
    }
#else
    build_tev_material(model, shape);
#endif'''
    if old_tev in source:
        source = source.replace(old_tev, new_tev, 1)
    from adapt_native_materials import adapt_avdisp
    from adapt_dynamic_vertices import adapt as adapt_dynamic
    from adapt_particles import adapt_avdisp as adapt_particles
    from adapt_scene_packets import adapt_avdisp as adapt_scene_packets
    # The hardware combined run regressed material CPU time. Keep complete
    # native stage templates, but withdraw generic command recording/replay
    # and its per-draw copied material keys. The lab adapter stays testable.
    source = adapt_scene_packets(adapt_particles(adapt_dynamic(adapt_avdisp(source))))
    from adapt_prepared_gma import adapt as adapt_prepared_gma
    return adapt_actor_jobs(adapt_water_skin_pose(adapt_skinning(adapt_prepared_gma(source))))


SKINNING = r'''
#ifdef __ARM_NEON
#include <arm_neon.h>
typedef float32x4_t SmbitaSkinVec;
#define smbita_skin_mul(v, n) vmulq_n_f32((v), (n))
#define smbita_skin_add(a, b) vaddq_f32((a), (b))
#else
typedef float SmbitaSkinVec __attribute__((vector_size(16)));
#define smbita_skin_mul(v, n) ((v) * (n))
#define smbita_skin_add(a, b) ((a) + (b))
#endif
typedef struct { SmbitaSkinVec x, y, z, translation; } SmbitaSkinMatrix;

static inline SmbitaSkinMatrix smbita_skin_pack_matrix(const float *m)
{
#ifdef __ARM_NEON
    const float32x4x2_t top = vtrnq_f32(vld1q_f32(m), vld1q_f32(m + 4));
    const float32x4x2_t bottom = vtrnq_f32(vld1q_f32(m + 8), vdupq_n_f32(0));
    return (SmbitaSkinMatrix){
        vcombine_f32(vget_low_f32(top.val[0]), vget_low_f32(bottom.val[0])),
        vcombine_f32(vget_low_f32(top.val[1]), vget_low_f32(bottom.val[1])),
        vcombine_f32(vget_high_f32(top.val[0]), vget_high_f32(bottom.val[0])),
        vcombine_f32(vget_high_f32(top.val[1]), vget_high_f32(bottom.val[1]))};
#else
    return (SmbitaSkinMatrix){{m[0],m[4],m[8],0}, {m[1],m[5],m[9],0},
                              {m[2],m[6],m[10],0}, {m[3],m[7],m[11],0}};
#endif
}

#ifndef __ARM_NEON
static inline SmbitaSkinVec smbita_skin_transform(const SmbitaSkinMatrix *matrix, const float *v)
{
    SmbitaSkinVec xy = smbita_skin_add(smbita_skin_mul(matrix->x, v[0]),
                                     smbita_skin_mul(matrix->y, v[1]));
    return smbita_skin_add(xy, smbita_skin_mul(matrix->z, v[2]));
}
#endif

typedef struct {
    const u8 *src;
    u8 *dst;
    u32 count;
    float *const *slots;
} SmbitaSkinRange;

static void smbita_skin_range(void *arg)
{
    const SmbitaSkinRange *range = arg;
    const u8 *src = range->src;
    u8 *dst = range->dst;
    enum { PACKED_MATRICES = 32 };
    SmbitaSkinMatrix matrices[PACKED_MATRICES];
    unsigned packed_slot[PACKED_MATRICES] = {0};

    for (u32 i = 0; i < range->count; ++i, dst += 0x40) {
        SmbitaSkinVec position = {0}, normal = {0};
        u32 bones = dst[0x34];
        for (u32 k = 0; k < bones; ++k, src += 0x20) {
            const float *s = (const float *)src;
            u32 slot = *(const u16 *)(src + 0x18);
            if (slot >= AVDISP_MTX_SLOTS || !range->slots[slot]) slot = AVDISP_MTX_SLOTS;
            unsigned bucket = slot % PACKED_MATRICES;
            SmbitaSkinMatrix *matrix = &matrices[bucket];
            if (packed_slot[bucket] != slot + 1) {
                const float *m = slot == AVDISP_MTX_SLOTS ? s_identity_mtx : range->slots[slot];
                *matrix = smbita_skin_pack_matrix(m);
                packed_slot[bucket] = slot + 1;
            }
            float weight = *(const float *)(src + 0x1c);
#ifdef __ARM_NEON
            const float32x2_t xy = vld1_f32(s), zx = vld1_f32(s + 2), yz = vld1_f32(s + 4);
            float32x4_t p = vaddq_f32(vmulq_lane_f32(matrix->x, xy, 0), vmulq_lane_f32(matrix->y, xy, 1));
            float32x4_t n = vaddq_f32(vmulq_lane_f32(matrix->x, zx, 1), vmulq_lane_f32(matrix->y, yz, 0));
            p = vaddq_f32(vaddq_f32(p, vmulq_lane_f32(matrix->z, zx, 0)), matrix->translation);
            n = vaddq_f32(n, vmulq_lane_f32(matrix->z, yz, 1));
            position = vaddq_f32(position, vmulq_n_f32(p, weight));
            normal = vaddq_f32(normal, n);
#else
            SmbitaSkinVec p = smbita_skin_add(smbita_skin_transform(matrix, s), matrix->translation);
            position = smbita_skin_add(position, smbita_skin_mul(p, weight));
            /* The original GX skinning weights position and sums normals as-is. */
            normal = smbita_skin_add(normal, smbita_skin_transform(matrix, s + 3));
#endif
        }
        float *out = (float *)dst;
#ifdef __ARM_NEON
        vst1q_f32(out, position);
        vst1_f32(out + 3, vget_low_f32(normal));
        vst1q_lane_f32(out + 5, normal, 2);
#else
        out[0] = position[0]; out[1] = position[1]; out[2] = position[2];
        out[3] = normal[0]; out[4] = normal[1]; out[5] = normal[2];
#endif
    }
}

static void skin_transform(u8 *ph)
{
    const struct DeformHeader *h = (const struct DeformHeader *)ph;
    SmbitaSkinRange whole = {ph + h->skinSrcOff, ph + h->vtxArrayOff, h->vtxCount, s_mtx_slot};
#ifdef __vita__
    const int actor = smbita_actor_render_scope != 0;
    const int split_lava = &smbita_lava_wave_active && smbita_lava_wave_active && smbita_core0_feature(4u);
    if (whole.count >= 192 && !actor && split_lava) {
        /* Both jobs only read the same palette while producing disjoint
         * vertices. Join before allowing another model to replace slots. */
        float *slots[AVDISP_MTX_SLOTS];
        memcpy(slots, whole.slots, sizeof slots);
        const unsigned middle = whole.count / 2u;
        size_t skip = 0;
        for (unsigned i = 0; i < middle; ++i) skip += whole.dst[i * 0x40 + 0x34];
        SmbitaSkinRange tail = {whole.src + skip * 0x20, whole.dst + middle * 0x40,
                                whole.count - middle, slots};
        if (smbita_wave_jobs_begin(smbita_skin_range, &tail)) {
            whole.count = middle;
            whole.slots = slots;
            smbita_skin_range(&whole);
            smbita_wave_jobs_wait();
            smbita_wave_vertices += tail.count;
            return;
        }
    }
    if (actor) smbita_actor_job_note(1, whole.count, 0, 0);
#endif
    smbita_skin_range(&whole);
}
'''


def adapt_wave_vertices(source):
    start = source.index('                for (v = 0; v < count; v++, dst += 16) {')
    end = source.index('\n            }\n            if (dup)', start)
    loop = source[start:end]
    assert 'vm = s_gx_slot_mtx[slot]' in loop
    loop = '\n'.join(line[16:] if line.startswith(' ' * 16) else line for line in loop.splitlines())
    loop = loop.replace('s_gx_slot_mtx[slot]', 'job->slots[slot]')
    loop = loop.replace('col->useVtxColor', 'job->color').replace('s_post_in_tev', 'job->post_in_tev')
    loop = loop.replace('s_multi_tc', 'job->multi_tc')
    loop = loop.replace('post_color_u8((float)', 'smbita_wave_color(job, (float)')
    helper = r'''
#include "vita_render_jobs.h"
#include "vita_load_prof.h"
extern unsigned smbita_lava_wave_active __attribute__((weak));
typedef struct {
    const u8 *p;
    float *dst;
    const float *vm;
    const float (*slots)[12];
    unsigned count, texMtxSkip, highTexMask;
    int usePnMtx, hasNrm, hasClr0, hasClr1, hasTex0, s16fmt, emitTex;
    int color, post_in_tev, multi_tc;
    float defR, defG, defB, defA;
    float post_mult[4], post_add[4];
} SmbitaWaveDecode;

static u8 smbita_wave_color(const SmbitaWaveDecode *job, float color, unsigned index) {
    float value = color * job->post_mult[index] + job->post_add[index] * 255.0f;
    if (value <= 0.0f) return 0;
    if (value >= 255.0f) return 255;
    return (u8)value;
}

static void smbita_wave_decode(void *arg) {
    SmbitaWaveDecode *job = arg;
    const u8 *p = job->p;
    float *dst = job->dst;
    const float *vm = job->vm;
    unsigned count = job->count, v;
    unsigned texMtxSkip = job->texMtxSkip, highTexMask = job->highTexMask;
    int usePnMtx = job->usePnMtx, hasNrm = job->hasNrm, hasClr0 = job->hasClr0;
    int hasClr1 = job->hasClr1, hasTex0 = job->hasTex0, s16fmt = job->s16fmt, emitTex = job->emitTex;
    float defR = job->defR, defG = job->defG, defB = job->defB, defA = job->defA;
    const float inv255 = 1.0f / 255.0f;
''' + '\n'.join('    '+line if line else line for line in loop.splitlines()) + r'''
    job->p = p;
    job->vm = vm;
}

#ifdef __vita__
typedef struct {
    const u8 *src;
    unsigned first, count;
} SmbitaLavaStrip;

typedef struct {
    SmbitaWaveDecode decode;
    const SmbitaLavaStrip *strips;
    unsigned count;
} SmbitaLavaBatch;

static void smbita_decode_lava_batch(void *input) {
    const SmbitaLavaBatch *batch = input;
    SmbitaWaveDecode decode = batch->decode;
    for (unsigned i = 0; i < batch->count; ++i) {
        const SmbitaLavaStrip *strip = batch->strips + i;
        decode.p = strip->src;
        decode.count = strip->count;
        decode.dst = batch->decode.dst + strip->first * 16u;
        smbita_wave_decode(&decode);
    }
}

/* The large Lava draws are ordinary strips joined by gx_core. Plan all
 * strips before touching GX. Publish a single job with disjoint vertex
 * ranges, then duplicate the same seam vertices as core_begin. */
static int smbita_replay_lava_batch(const u8 *p, const u8 *end, SmbitaWaveDecode decode) {
    enum { STRIP_LIMIT = 1024, VERTEX_LIMIT = 16384 };
    static SmbitaLavaStrip strips[STRIP_LIMIT];
    unsigned fmt = 0, stride = 0, count = 0, total = 0, vertices = 0;
    while (p < end) {
        unsigned op = *p++;
        if (!op) continue;
        if ((op & 0xF8u) != 0x98u || end - p < 2 || count == STRIP_LIMIT) return 0;
        if (!stride) {
            fmt = op & 7u;
            decode.s16fmt = fmt == 1u;
            stride = (unsigned)decode.usePnMtx + decode.texMtxSkip +
                (1u + decode.hasNrm) * (decode.s16fmt ? 6u : 12u) +
                (decode.hasClr0 + decode.hasClr1) * 4u +
                decode.hasTex0 * (decode.s16fmt ? 4u : 8u);
            for (unsigned attr = 14; attr <= 20; ++attr)
                if (decode.highTexMask & (1u << attr)) stride += decode.s16fmt && attr <= 15 ? 4u : 8u;
        } else if ((op & 7u) != fmt) {
            return 0;
        }
        const unsigned n = rd_u16(p);
        p += 2;
        const unsigned first = total ? total + ((total & 1u) ? 3u : 2u) : 0;
        if (!n || n > (size_t)(end - p) / stride || first + n > VERTEX_LIMIT) return 0;
        strips[count++] = (SmbitaLavaStrip){p, first, n};
        total = first + n;
        vertices += n;
        p += n * stride;
    }
    if (vertices < 512 || count < 2) return 0;

    unsigned split = 1, left = strips[0].count;
    while (split < count - 1 && left < vertices * 3u / 5u) left += strips[split++].count;
    if (vertices - left < 128) return 0;
    unsigned slot = 0;
    if (decode.usePnMtx) {
        for (unsigned n = split; n; --n) {
            const SmbitaLavaStrip *strip = &strips[n - 1];
            for (unsigned i = strip->count; i; --i) {
                const unsigned candidate = strip->src[(i - 1) * stride] / 3u;
                if (candidate < 10) { slot = candidate; goto have_slot; }
            }
        }
    }
have_slot:
    GXBegin(0x98, (int)fmt, (u16)total);
    int duplicate = 0;
    float *dst = smbita_gx_dl_alloc((int)total, decode.emitTex && decode.hasTex0, &duplicate);
    if (!dst) return 0;
    decode.dst = dst;
    SmbitaLavaBatch head = {decode, strips, split};
    SmbitaLavaBatch tail = {decode, strips + split, count - split};
    tail.decode.vm = decode.slots[slot];
    int parallel = smbita_wave_jobs_begin(smbita_decode_lava_batch, &tail);
    smbita_decode_lava_batch(&head);
    if (parallel) {
        smbita_wave_jobs_wait();
        smbita_wave_vertices += vertices - left;
    } else {
        smbita_decode_lava_batch(&tail);
    }

    for (unsigned i = 1; i < count; ++i) {
        const unsigned previous = strips[i - 1].first + strips[i - 1].count;
        const unsigned first = strips[i].first;
        for (unsigned j = previous; j + 1 < first; ++j)
            memcpy(dst + j * 16u, dst + (previous - 1) * 16u, 64);
        memcpy(dst + (first - 1) * 16u, dst + first * 16u, 64);
    }
    if (duplicate) memcpy(dst - 16, dst, 64);
    if (smbita_core0_audit) {
        for (unsigned i = 0; i < count; ++i) smbita_lava_audit_decode(LAVA_VERT_LIST_BULK, strips[i].count);
        smbita_wave_candidates += vertices;
    }
    GXEnd();
    return 1;
}
#endif
'''
    shared = r'''        .vm = vm, .slots = s_gx_slot_mtx,
        .texMtxSkip = texMtxSkip, .highTexMask = highTexMask, .usePnMtx = usePnMtx,
        .hasNrm = hasNrm, .hasClr0 = hasClr0, .hasClr1 = hasClr1, .hasTex0 = hasTex0,
        .emitTex = emitTex, .color = col->useVtxColor, .post_in_tev = s_post_in_tev, .multi_tc = s_multi_tc,
        .defR = defR, .defG = defG, .defB = defB, .defA = defA,
'''
    init = '''    SmbitaWaveDecode layout = {\n''' + shared + '''    };
    if (layout.color && !layout.post_in_tev) {
        memcpy(layout.post_mult, s_postMult, sizeof layout.post_mult);
        memcpy(layout.post_add, s_postAdd, sizeof layout.post_add);
    }
#ifdef __vita__
    if (hasPos && size >= 8192 && &smbita_lava_wave_active &&
        (smbita_lava_wave_active == LAVA_DRAW_BASE || smbita_lava_wave_active == LAVA_DRAW_SCROLL) &&
        smbita_core0_feature(4u) && smbita_replay_lava_batch(p, end, layout)) p = end;
#endif
'''
    replacement = r'''                SmbitaWaveDecode job = layout;
                job.p = p;
                job.dst = dst;
                job.vm = vm;
                job.count = count;
                job.s16fmt = s16fmt;
                smbita_wave_decode(&job);
                p = job.p;
                vm = job.vm;'''
    pre = source[:start].replace('    while (p < end) {', init+'    while (p < end) {', 1)
    pre = pre.replace('static void parse_disp_list(', helper+'static void parse_disp_list(', 1)
    return pre + replacement + source[end:]


def adapt_skinning(source):
    from adapt_gx_state_guards import function_span

    start, _, end = function_span(source, "skin_transform")
    body = source[start:end]
    if "u32 nbones = dst[0x34];" not in body or "src += 0x20" not in body:
        raise ValueError("Review the skinning source layout")
    return source[:start] + SKINNING + source[end:]


def adapt_water_skin_pose(source):
    from adapt_gx_state_guards import function_span

    a = source.index('static int smbita_deform_prepared(')
    b = source.index('\n}', a) + 2
    deform = source[a:b]
    lookup = '    const SmbitaTopology *t=smbita_scene_topology(indices,entries,compressed);'
    if deform.count(lookup) != 1:
        raise ValueError('Review the Water indexed geometry lookup')
    deform = deform.replace(lookup, '''#ifdef __vita__
    int water_stream = 0;
    const struct GMAModel *previous_owner = s_scene_deform_owner;
    if (!compressed && water_pose.cloth && water_pose.model &&
        smbita_core0_feature(2048u) && smbita_scene_model_serial(water_pose.model)) {
        const u8 *header = (const u8 *)water_pose.model + water_pose.model->headerSize;
        const struct DeformHeader *deform = (const void *)header;
        water_stream = base == header + deform->vtxArrayOff;
        if (water_stream) s_scene_deform_owner = water_pose.model;
    }
#endif
''' + lookup + '''
#ifdef __vita__
    s_scene_deform_owner = previous_owner;
#endif''', 1)
    point = '    if(!t)return 0;'
    if deform.count(point) != 1:
        raise ValueError('Review packed Water vertex capture boundary')
    deform = deform.replace(point, point + '''
#ifdef __vita__
    if (water_stream) {
        WaterVertexKey key;
        water_vertex_key(&key, indices, entries, t->count, col, emitTex, compressed);
        float *fresh = NULL;
        const float *cached = water_cached_vertices(&key, &fresh);
        if (cached) {
            if (fresh) smbita_deform_write_vertices(fresh, t, base, col, emitTex, compressed);
            if (smbita_gx_dl_replay(compressed ? 0x99 : 0x98, emitTex, cached, (int)t->count)) {
                ++g_smbita_scene_stats[SCENE_TOPO_EMIT];
                return 1;
            }
        }
    }
#endif''', 1)
    source = source[:a] + deform + source[b:]
    _, _, end = function_span(source, "skin_transform")
    tail = source[end:]
    marker = '            skin_transform(ph);'
    if tail.count(marker) != 1:
        raise ValueError("Review skinned Water pose boundary")
    tail = tail.replace(marker, '''#ifdef __vita__
            skin_water_pose(model, ph);
#else
            skin_transform(ph);
#endif''', 1)
    return source[:end] + '''
#ifdef __vita__
#include "gx_water_pose.inc"
#include "gx_water_vertices.inc"
#endif
''' + tail


def adapt_actor_jobs(source):
    # The pack hook sees the same topology, color and texture mode as the
    # existing emitter, including material callbacks and late pass changes.
    from adapt_gx_state_guards import function_span
    _, _, end = function_span(source, 'smbita_deform_f32', return_type='inline void')
    source = source[:end] + '\n#ifdef __vita__\n#include "gx_actor_jobs.inc"\n#endif\n' + source[end:]
    marker = '            skin_water_pose(model, ph);'
    if source.count(marker) != 1:
        raise ValueError('Review the actor skinning boundary')
    source = source.replace(marker, '            if (!smbita_actor_use_skin(model, ph)) skin_water_pose(model, ph);', 1)
    marker = 'static void smbita_deform_write_vertices('
    start = source.index(marker)
    body = source.index('#ifdef __vita__', start)
    source = source[:body] + source[body:].replace('#ifdef __vita__', '''#ifdef __vita__
    if (smbita_actor_copy_packed(bulk, t, base, col, emitTex, compressed)) return;''', 1)
    return source


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    result = adapt(args.source.read_text())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(result)


if __name__ == '__main__':
    main()
