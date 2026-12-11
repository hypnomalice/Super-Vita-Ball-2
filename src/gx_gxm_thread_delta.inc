/* Each end owns its copy. Only changed, shader-visible ranges cross the
 * queue; an inactive range is refreshed before its next use. */
typedef struct { GxDrawConsts draw; GxTevConsts tev; } RtConstants;
typedef struct { uint64_t mask; uint8_t stages, ind_stages; unsigned char data[]; } RtDelta;

enum RtRange { RT_FIXED, RT_STAGE, RT_INDIRECT, RT_TEXMTX, RT_POSTMTX, RT_FRAME_DRAW, RT_FRAME_LIGHTS };
typedef struct { uint16_t offset, bytes; uint8_t kind, coord; } RtField;
enum {
    RT_DRAW_PROJ, RT_DRAW_MV, RT_DRAW_NRM, RT_DRAW_MODE, RT_DRAW_TG, RT_DRAW_TG2,
    RT_DRAW_ACMP, RT_DRAW_TEV_C0, RT_DRAW_TEV_C1, RT_DRAW_FOG, RT_DRAW_FOG_COLOR,
    RT_DRAW_EFB_SCALE, RT_DRAW_TEXMTX0
};
#define RT_FIELD(member, kind) {offsetof(RtConstants, member), sizeof(((RtConstants *)0)->member), kind, 0}
#define RT_FIXED_FIELD(member) RT_FIELD(member, RT_FIXED)
#define RT_ARRAY_FIELD(member, kind, coord) {offsetof(RtConstants, member[coord]), sizeof(((RtConstants *)0)->member[0]), kind, coord}
#define RT_MATRIX_FIELDS(member, kind) \
    RT_ARRAY_FIELD(member, kind, 0), RT_ARRAY_FIELD(member, kind, 1), \
    RT_ARRAY_FIELD(member, kind, 2), RT_ARRAY_FIELD(member, kind, 3), \
    RT_ARRAY_FIELD(member, kind, 4), RT_ARRAY_FIELD(member, kind, 5), \
    RT_ARRAY_FIELD(member, kind, 6), RT_ARRAY_FIELD(member, kind, 7)
static const RtField rt_fields[] = {
    [RT_DRAW_PROJ] = RT_FIELD(draw.proj, RT_FRAME_DRAW),
    [RT_DRAW_MV] = RT_FIXED_FIELD(draw.mv),
    [RT_DRAW_NRM] = RT_FIXED_FIELD(draw.nrm),
    [RT_DRAW_MODE] = RT_FIXED_FIELD(draw.mode),
    [RT_DRAW_TG] = RT_FIXED_FIELD(draw.tg),
    [RT_DRAW_TG2] = RT_FIXED_FIELD(draw.tg2),
    [RT_DRAW_ACMP] = RT_FIXED_FIELD(draw.acmp),
    [RT_DRAW_TEV_C0] = RT_FIXED_FIELD(draw.tev_c0),
    [RT_DRAW_TEV_C1] = RT_FIXED_FIELD(draw.tev_c1),
    [RT_DRAW_FOG] = RT_FIELD(draw.fog, RT_FRAME_DRAW),
    [RT_DRAW_FOG_COLOR] = RT_FIELD(draw.fog_color, RT_FRAME_DRAW),
    [RT_DRAW_EFB_SCALE] = RT_FIELD(draw.efb_scale, RT_FRAME_DRAW),
    [RT_DRAW_TEXMTX0] = RT_MATRIX_FIELDS(draw.texmtx, RT_TEXMTX),
    RT_MATRIX_FIELDS(tev.tg_post, RT_POSTMTX),
    RT_FIXED_FIELD(tev.chan), RT_FIXED_FIELD(tev.chanfn), RT_FIXED_FIELD(tev.mat), RT_FIXED_FIELD(tev.amb),
    RT_FIELD(tev.lpos, RT_FRAME_LIGHTS), RT_FIELD(tev.ldir, RT_FRAME_LIGHTS), RT_FIELD(tev.lcos, RT_FRAME_LIGHTS),
    RT_FIELD(tev.ldist, RT_FRAME_LIGHTS), RT_FIELD(tev.lcol, RT_FRAME_LIGHTS),
    RT_ARRAY_FIELD(tev.cin, RT_STAGE, 0), RT_ARRAY_FIELD(tev.ain, RT_STAGE, 0),
    RT_ARRAY_FIELD(tev.cop, RT_STAGE, 0), RT_ARRAY_FIELD(tev.aop, RT_STAGE, 0),
    RT_ARRAY_FIELD(tev.ord, RT_STAGE, 0), RT_FIXED_FIELD(tev.konst), RT_FIXED_FIELD(tev.reg),
    RT_FIXED_FIELD(tev.misc), RT_ARRAY_FIELD(tev.iord, RT_INDIRECT, 0),
    RT_FIXED_FIELD(tev.imtx), RT_ARRAY_FIELD(tev.tind, RT_STAGE, 0)
};
#undef RT_MATRIX_FIELDS
#undef RT_ARRAY_FIELD
#undef RT_FIXED_FIELD
#undef RT_FIELD
enum { RT_FIELDS = sizeof(rt_fields) / sizeof(rt_fields[0]) };
_Static_assert(RT_FIELDS <= 64, "render constant delta mask");


static unsigned rt_field_size(const RtField *field, unsigned stages, unsigned ind_stages) {
    if (field->kind == RT_STAGE) return field->bytes * stages;
    if (field->kind == RT_INDIRECT) return field->bytes * ind_stages;
    return field->bytes;
}

static const unsigned char *rt_field_source(const GxDrawConsts *draw, const GxTevConsts *tev, const RtField *field) {
    if (field->offset < offsetof(RtConstants, tev)) return (const unsigned char *)draw + field->offset;
    return (const unsigned char *)tev + (field->offset - offsetof(RtConstants, tev));
}

static void rt_delta_apply(RtConstants *state, const RtDelta *command) {
    const unsigned char *data = command->data;
    for (uint64_t mask = command->mask; mask; mask &= mask - 1u) {
        const RtField *field = rt_fields + __builtin_ctzll(mask);
        const unsigned bytes = rt_field_size(field, command->stages, command->ind_stages);
        memcpy((unsigned char *)state + field->offset, data, bytes);
        data += bytes;
    }
}
