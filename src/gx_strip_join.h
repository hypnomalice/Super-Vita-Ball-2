#ifndef SMBITA_GX_STRIP_JOIN_H
#define SMBITA_GX_STRIP_JOIN_H
#include <stdint.h>
#include <string.h>

/* Join complete GX strips, preserving each strip's starting winding. A dry
 * run (dst == NULL) performs the same size and format checks before allocation. */
typedef struct {
    unsigned count, strips, stride, format;
} SmbitaStripJoin;

static int smbita_join_oriented_list(SmbitaStripJoin *join, unsigned attrs, const uint8_t *dl,
                                     size_t size, uint8_t *dst, size_t capacity, int reverse) {
    if (!(attrs & (1u << 9)) || (attrs & ~0x1ffe00u) || capacity < 3) return 0;
    const uint8_t *end = dl + size;
    while (dl < end) {
        unsigned op = *dl++;
        if (!op) continue;
        unsigned prim = op & 0xf8u;
        if ((prim != 0x98 && prim != 0x90 && prim != 0x80) || (op & 7u) > 1 ||
            end - dl < 2) return 0;
        unsigned count = (dl[0] << 8) | dl[1];
        dl += 2;
        unsigned compact = op & 1u;
        unsigned stride = compact ? 6 : 12;
        if (attrs & (1u << 10)) stride += compact ? 6 : 12;
        if (attrs & (1u << 11)) stride += 4;
        if (attrs & (1u << 12)) stride += 4;
        for (unsigned t = 13; t <= 20; ++t)
            if (attrs & (1u << t)) stride += compact && t <= 15 ? 4 : 8;
        if (count < 3 || count > (size_t)(end - dl) / stride ||
            (join->strips && (op != join->format || stride != join->stride))) return 0;
        /* Never complete a partial independent triangle/quad with vertices
         * belonging to the next input. Leave such lists on the GX path. */
        if ((prim == 0x90 && count % 3u) || (prim == 0x80 && count % 4u)) return 0;
        if (reverse && prim == 0x80) return 0;
        unsigned bridge = 0;
        if (prim == 0x98)
            bridge = join->strips ? 2u + ((join->count & 1u) ^ (unsigned)reverse) : (unsigned)reverse;
        unsigned total = join->count + count + bridge;
        if (total > 8192 || total > (capacity - 3) / stride) return 0;
        if (dst) {
            uint8_t *p = dst + 3 + join->count * stride;
            if (bridge && join->strips) {
                memcpy(p, p - stride, stride);
                p += stride;
                for (unsigned i = 1; i < bridge; ++i, p += stride) memcpy(p, dl, stride);
            } else if (bridge) {
                memcpy(p, dl, stride);
                p += stride;
            }
            if (reverse && prim == 0x90) {
                for (unsigned i = 0; i < count; i += 3) {
                    const uint8_t *tri = dl + i * stride;
                    memcpy(p, tri + stride, stride);
                    memcpy(p + stride, tri, stride);
                    memcpy(p + 2 * stride, tri + 2 * stride, stride);
                    p += 3 * stride;
                }
            } else memcpy(p, dl, count * stride);
            dst[0] = op;
            dst[1] = (uint8_t)(total >> 8);
            dst[2] = (uint8_t)total;
        }
        dl += count * stride;
        ++join->strips;
        join->count = total;
        join->format = op;
        join->stride = stride;
    }
    return 1;
}

static int smbita_join_list(SmbitaStripJoin *join, unsigned attrs, const uint8_t *dl,
                            size_t size, uint8_t *dst, size_t capacity) {
    return smbita_join_oriented_list(join, attrs, dl, size, dst, capacity, 0);
}
#endif
