/* Included after draw_shape so the combined list takes the same material,
 * culling, texture and static-buffer path as the original geometry. */
#include "gx_strip_join.h"

static int smbita_same_shape_material(const struct GMAShape *a, const struct GMAShape *b) {
    /* Flags, all colours, alpha, layer count/indices, vertex descriptors and
     * list winding precede mtxIndices. Exclude transforms indexed by vertices. */
    return !memcmp(a, b, 0x20) && a->blendFactors == b->blendFactors;
}

static unsigned smbita_draw_joined_shapes(struct GMAModel *model, SmbitaShapePacket *packets,
                                          unsigned remaining, int parent_inside) {
    SmbitaShapePacket *p = packets;
    struct GMAShape *first = (struct GMAShape *)p->shape;
    if (!p->join_checked) {
        p->join_checked = 1;
        if (first->dispListFlags != 1 || (first->vtxAttrs & 511u)) return 0;
        size_t available = sizeof s_join_lists - s_join_used;
        if (available > 65536) available = 65536;
        SmbitaStripJoin plan = {0};
        unsigned n = 0;
        while (n < remaining && n < 16) {
            const struct GMAShape *s = packets[n].shape;
            if (!s || s->dispListFlags != 1 || s->dispListSizes[0] == 0 ||
                !smbita_same_shape_material(first, s)) break;
            SmbitaStripJoin next = plan;
            if (!smbita_join_list(&next, s->vtxAttrs, (const u8 *)s + 0x60,
                                  s->dispListSizes[0], NULL, available) ||
                next.strips == plan.strips) break;
            plan = next;
            ++n;
        }
        if (n < 2) return 0;
        unsigned bytes = 3u + plan.count * plan.stride;
        SmbitaStripJoin write = {0};
        for (unsigned i = 0; i < n; ++i) {
            const struct GMAShape *s = packets[i].shape;
            if (!smbita_join_list(&write, s->vtxAttrs, (const u8 *)s + 0x60,
                                  s->dispListSizes[0], s_join_lists + s_join_used, bytes)) return 0;
        }
        p->join_offset = s_join_used;
        p->join_size = bytes;
        p->join_attrs = first->vtxAttrs;
        p->join_shapes = n;
        s_join_used += bytes;
    }
    unsigned n = p->join_shapes;
    if (!n || n > remaining || first->dispListFlags != 1 || first->vtxAttrs != p->join_attrs) return 0;
    /* The game may recolour a material after loading. Always bind its live
     * values and fall back if the members stop sharing it. */
    for (unsigned i = 1; i < n; ++i)
        if (!smbita_same_shape_material(first, packets[i].shape)) return 0;
    /* All-or-none culling prevents a whole offscreen run from undoing the
     * existing per-shape cull. Partially visible runs retain GPU clipping. */
    if (!parent_inside && smbita_gx_scene_visible) {
        unsigned i = 0;
        while (i < n && !smbita_gx_scene_visible(&packets[i].bounds)) ++i;
        if (i == n) return n;
    }
    struct DrawColor col;
    int textured = bind_shape_material(model, first, &col);
    GXSetCullMode_cached(first->flags & SHAPE_FLAG_DOUBLE_SIDED ? CULL_NONE : static_cull(0));
    parse_disp_list(model, s_join_lists + p->join_offset, p->join_size, first->vtxAttrs, &col, textured);
    g_smbita_join_saved += n - 1;
    return n;
}
