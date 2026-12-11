"""Prepare complete diffuse materials at GMA load, retaining live texture ownership."""


def stage_table():
    """Immutable GX input vectors for the supported complete blend equations."""
    table = []
    for color_in, alpha_in in ((10, 5), (2, 1), (0, 0)):
        rgb = [(15, 8, color_in, 15), (15, 8, 12, color_in),
               (15, 8, 12, color_in), (15, 15, 15, color_in)]
        alpha = [(7, 4, alpha_in, 7), (4, 7, 7, alpha_in),
                 (4, 7, 7, alpha_in), (7, 7, 7, alpha_in), (7, 7, 7, 4)]
        for cm, c in enumerate(rgb):
            for am, a in enumerate(alpha):
                parts = [c, a, (int(cm == 2), 0, 0, 1), (int(am == 2), 0, 0, 1)]
                table.append("    {" + ", ".join("{" + ",".join(map(str, v)) + "}" for v in parts) + "}")
    return ",\n".join(table)


def change(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Review GMA material adapter at " + old[:64])
    return text.replace(old, new, 1)


def adapt(source):
    marker = "static void build_tev_material(struct GMAModel *model, struct GMAShape *shape)"
    prefix = r'''
typedef struct { int color[4], alpha[4], cop[4], aop[4]; } PreparedGmaStage;
static const PreparedGmaStage prepared_stages[] = {
STAGE_TABLE
};
/* Hints contain only normalized control data. Resolve every texture from the
 * current model even on a hit. Revalidate fields that games can edit live. */
typedef struct {
    const struct GMAShape *shape;
    u8 count, input, ids[3], modes[3], program[3];
} PreparedGmaShape;
static PreparedGmaShape prepared_shapes[4096];
extern int smbita_prepared_gma_stage __attribute__((weak));
extern s16 current_stage_id __attribute__((weak));
unsigned smbita_prepared_gma_hits;
static unsigned prepared_bin(const struct GMAShape *shape) {
    uintptr_t id = (uintptr_t)shape;
    return ((id >> 5) ^ (id >> 15)) & 4095u;
}
static int diffuse_flags(u32 flags) {
    return !(flags & (TEV_LAYER_ALPHA_BLEND | TEV_LAYER_TYPE3 | TEV_LAYER_VIEW_SPECULAR |
                      TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2));
}
static void prepare_gma_shape(struct GMAModel *model, struct GMAShape *shape) {
    if (!&smbita_prepared_gma_stage || !smbita_prepared_gma_stage ||
        (model->flags & (GCMF_SKIN | GCMF_EFFECTIVE | GCMF_STITCHING)) ||
        (shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) ||
        !shape->tevLayerCount || shape->tevLayerCount > 3) return;
    struct GMATevLayer *layers = (void *)((u8 *)model + 0x40);
    PreparedGmaShape value = {0};
    value.shape = shape;
    value.count = shape->tevLayerCount;
    value.input = !!((shape->flags & 1u) && !(shape->flags & SHAPE_FLAG_VERT_COLORS));
    for (unsigned i = 0; i < value.count; ++i) {
        unsigned id = shape->tevLayerIdxs[i];
        if (id >= model->tevLayerCount || id > 255) return;
        const struct GMATevLayer *layer = layers + id;
        unsigned mode = layer->blendMode[3], cm = mode & 15, am = mode >> 4;
        if (!diffuse_flags(layer->flags) || cm > 3 || am > 4) return;
        value.ids[i] = id;
        value.modes[i] = mode;
        value.program[i] = (i ? 2 : value.input) * 20 + cm * 5 + am;
    }
    prepared_shapes[prepared_bin(shape)] = value;
}
static const PreparedGmaShape *prepared_gma_lookup(struct GMAModel *model, struct GMAShape *shape) {
    if (!&smbita_prepared_gma_stage || !smbita_prepared_gma_stage || !&current_stage_id ||
        current_stage_id != smbita_prepared_gma_stage || s_avdisp_flag_320 || s_custom_material_cb ||
        (shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) ||
        (model->flags & (GCMF_SKIN | GCMF_EFFECTIVE | GCMF_STITCHING))) return NULL;
    const PreparedGmaShape *p = prepared_shapes + prepared_bin(shape);
    if (p->shape != shape || p->count != shape->tevLayerCount ||
        p->input != !!((shape->flags & 1u) && !(shape->flags & SHAPE_FLAG_VERT_COLORS))) return NULL;
    const struct GMATevLayer *layers = (const void *)((u8 *)model + 0x40);
    for (unsigned i = 0; i < p->count; ++i) {
        unsigned id = p->ids[i];
        if (id != shape->tevLayerIdxs[i] || id >= model->tevLayerCount ||
            !diffuse_flags(layers[id].flags) || p->modes[i] != layers[id].blendMode[3]) return NULL;
    }
    return p;
}
'''.replace("STAGE_TABLE", stage_table())
    source = change(source, marker, prefix + marker[:-1] + ", const PreparedGmaShape *prepared)")
    marker = "    if (shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) {\n        int cin[4]"
    source = change(source, marker, r'''    if (prepared) {
        ++smbita_prepared_gma_hits;
        for (unsigned i = 0; i < prepared->count; ++i) {
            struct GMATevLayer *layer = layers + prepared->ids[i];
            const PreparedGmaStage *stage = prepared_stages + prepared->program[i];
            if (i == 1 && !s_multi_tc) { s_multi_tc = 1; gx_set_multi_texcoord(1); }
            GXLoadTexObj_cached(layer->texObj, i + 1);
            GXSetTexCoordGen(i, 1, 4 + i, (layer->flags & 0x20000u) ? 36 : 60);
            smbita_gx_tev_stage(i, i, i + 1, stage->color, stage->alpha, stage->cop, stage->aop);
        }
        tev.tevStage = tev.texCoordId = prepared->count;
        tev.texMapId += prepared->count;
    } else if (shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL) {
        int cin[4]''')
    marker = "    int textured;\n    u32 src, dst;"
    source = change(source, marker, marker + "\n    const PreparedGmaShape *prepared = prepared_gma_lookup(model, shape);")
    marker = "int complete = s_avdisp_flag_320 == 0;\n        if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL))"
    source = change(source, marker, marker.replace("if (!(", "if (!prepared && !("))
    marker = "GXLoadTexMtxImm(s_avdispIdentityTexMtx, 36"
    source = change(source, marker, "if (!prepared || !s_custom_tex_mtx_on) " + marker)
    marker = "GXSetTexCoordGen(0 /* GX_TEXCOORD0 */, 1 /* GX_TG_MTX2x4 */,"
    source = change(source, marker, "if (!prepared) " + marker)
    source = source.replace("build_tev_material(model, shape);", "build_tev_material(model, shape, prepared);")
    marker = "            init_shape_render_flags(shape, tpl);"
    source = change(source, marker, marker + "\n            prepare_gma_shape(model, shape);")
    marker = "GXTexObj *g_init_gma_model_materials("
    pos = source.index(marker)
    return source[:pos] + "static void prepare_gma_shape(struct GMAModel *, struct GMAShape *);\n" + source[pos:]
