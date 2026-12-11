/* Included before draw_shape, after the standard material and list decoders. */
#include "gx_strip_join.h"

static int smbita_draw_face_pair(struct GMAModel *model, struct GMAShape *shape,
                                 const struct DrawColor *col, int textured) {
    if (shape->dispListFlags != 3 || (shape->vtxAttrs & 511u) ||
        g_smbita_actor_reference || s_custom_material_cb || s_avdisp_flag_320 ||
        smbita_scene_zero_gx_enabled() || (model->flags & (GCMF_STITCHING | GCMF_EFFECTIVE | GCMF_SKIN)))
        return 0;
    /* Respect the reference path for effect-owned background meshes. */
    if (!smbita_scene_model_can_cache(model)) return 0;
    extern int smbita_gxm_particle_registered(const void *) __attribute__((weak));
    if (smbita_gxm_particle_registered && smbita_gxm_particle_registered(model)) return 0;
    int two_sided = (shape->flags & SHAPE_FLAG_DOUBLE_SIDED) != 0;
    int front = two_sided ? CULL_NONE : static_cull(0);
    int back = two_sided ? CULL_NONE : static_cull(1);
    if (!two_sided && !((front == CULL_FRONT && back == CULL_BACK) ||
                        (front == CULL_BACK && back == CULL_FRONT))) return 0;
    unsigned reverse = !two_sided;
    unsigned a = shape->dispListSizes[0], b = shape->dispListSizes[1];
    if (!a || !b || a > 32768 || b > 32768) return 0;
    uintptr_t h = (uintptr_t)shape >> 4;
    SmbitaFacePair *p = &s_face_pairs[(h ^ (h >> 10)) & 1023u];
    if (p->shape != shape || p->attrs != shape->vtxAttrs || p->reverse != reverse ||
        p->sizes[0] != a || p->sizes[1] != b) {
        if (p->shape) return 0;
        *p = (SmbitaFacePair){.shape=shape,.attrs=shape->vtxAttrs,.sizes={a,b},.reverse=reverse};
        const u8 *start = (const u8 *)shape + 0x60;
        size_t available = sizeof s_join_lists - s_join_used;
        if (available > 65536u) available = 65536u;
        for (unsigned pass = 0; pass < 2; ++pass) {
            SmbitaStripJoin plan = {0};
            u8 *output = pass ? s_join_lists + s_join_used : NULL;
            if (!smbita_join_list(&plan, p->attrs, start, a, output, available) || !plan.count) return 0;
            unsigned first = plan.count;
            if (!smbita_join_oriented_list(&plan, p->attrs, start+a, b, output, available, reverse) ||
                plan.count == first) return 0;
            if (pass) {
                p->offset = s_join_used;
                p->bytes = 3u + plan.stride * plan.count;
                s_join_used += p->bytes;
            }
        }
    }
    if (!p->bytes) return 0;
    GXSetCullMode_cached(front);
    parse_disp_list(model, s_join_lists + p->offset, p->bytes, p->attrs, col, textured);
    GXSetCullMode_cached(back);
    ++g_smbita_face_pairs;
    return 1;
}
