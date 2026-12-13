#!/usr/bin/env python3
"""Apply audited background GX draw changes without altering game assets."""

import argparse
import re
from pathlib import Path
from adapt_gx_state_guards import function_span

EXPECTED = {"bg_lava": 1, "bg_pot": 1, "bg_wat2": 1, "quad_draw": 2}
BACKGROUND_MODELS = {"bg_jun2": 2, "bg_wat2": 7}
BEGIN = r"GXBegin\(0x90, 0, 8\);"
VERTEX = (
    r"\s*GXPosition3f32\(0\.0f, 0\.0f, (?P<z>-10\.0f|0\.0f)\);"
    r"(?P<color>\s*GXColor4u8\(0, 0, 0, 0\);|)"
    r"\s*GXTexCoord2f32\(0\.0f, 0\.0f\);"
)
REPEAT_VERTEX = (
    r"\s*GXPosition3f32\(0\.0f, 0\.0f, (?P=z)\);"
    r"(?P=color)"
    r"\s*GXTexCoord2f32\(0\.0f, 0\.0f\);"
)
LATCH_DRAW = re.compile(BEGIN + VERTEX + f"(?:{REPEAT_VERTEX}){{7}}" + r"(?=\s*(?:\}|GXBegin\())")
MODEL_DRAW = re.compile(
    r"^(?P<indent>[ \t]*)(?P<draw>avdisp_draw_model_\w+\((?P<model>\w+(?:->\w+)?)\);)",
    re.MULTILINE,
)

def batch_lava_embers(source):
    start, brace, end = function_span(source, "g_draw_lava_particles")
    body = source[start:end]
    if body.count("    emit_degenerate_tris();") != 2:
        raise ValueError("Review Lava ember color latch calls")
    body = body.replace("    emit_degenerate_tris();", "    smbita_gx_lava_embers(1);", 1)
    body = body.replace("                        GXSetTevKColor_cached(0, lastColor);\n"
                        "                        emit_degenerate_tris();\n", "", 1)
    for i in range(4):
        position = f"GXPosition3f32(quad[{i}].x, quad[{i}].y, quad[{i}].z);"
        if body.count(position) != 1:
            raise ValueError("Review Lava ember quad vertices")
        body = body.replace(position, position + "\n                    "
                            "GXColor4u8(lastColor.r, lastColor.g, lastColor.b, lastColor.a);")
    first_vertex = body.index('                    GXBegin(0x80, 0, 4);')
    finish_vertex = body.index('                    HFR_UNTAG();', first_vertex)
    scalar = body[first_vertex:finish_vertex]
    body = body[:first_vertex] + '''
                    if (bulk_embers)
                        smbita_gx_lava_ember_quad(quad, &lastColor);
                    else {
''' + ''.join('    ' + line for line in scalar.splitlines(True)) + '                    }\n' + body[finish_vertex:]
    descriptor = "    g_something_with_GX_vtx_desc(0x2200);"
    if body.count(descriptor) != 1 or "emit_degenerate_tris();" in body or "return;" in body:
        raise ValueError("Review Lava ember rendering scope")
    body = body.replace(descriptor, "    g_something_with_GX_vtx_desc(0x2A00);")
    body = body.replace("                    alpha = ember->alpha * fade;",
                        "                    if (reduce_embers && (n & 1)) continue;\n"
                        "                    alpha = ember->alpha * fade;", 1)
    body = body.replace("    smbita_gx_lava_embers(1);",
                        "    int reduce_embers = smbita_scene_quality_mask() & SMBITA_REDUCE_DECORATIVE_EFFECTS;\n"
                        "    smbita_gx_lava_embers(1);", 1)
    original = '''                    mtxa_from_mtx(sp78);
                    if (g_is_sphere_visible(&ember->pos, size) == 0)
                        continue;
                    mtxa_tf_point(&ember->pos, &curr);'''
    assert body.count(original) == 1
    body = body.replace(original, '''                    if (local_ember_math) {
                        scratch = &sp78;
                        curr = lava_ember_view(sp78, ember->pos);
                        if (!lava_ember_visible(curr, size)) continue;
                    } else {
                        mtxa_from_mtx(sp78);
                        if (!g_is_sphere_visible(&ember->pos, size)) continue;
                        mtxa_tf_point(&ember->pos, &curr);
                    }''', 1)
    body = body.replace('    int reduce_embers', '    const int local_ember_math = smbita_core0_feature(16384u);\n    int reduce_embers', 1)
    body = body.replace('    int reduce_embers', '''    const int bulk_embers = smbita_core0_feature(SMBITA_CORE0_BULK_EFFECTS);
    int reduce_embers''', 1)
    distance = '                    len = mathutil_vec_len(&curr);'
    assert body.count(distance) == 1
    body = body.replace(distance, '''                    if (bulk_embers) {
                        const float squared = curr.x * curr.x + curr.y * curr.y + curr.z * curr.z;
                        if (squared > 225.01f) continue;
                        /* Length only changes fade near the two boundaries. */
                        len = squared >= 1.001f && squared <= 195.99f ? 2.0f : mathutil_vec_len(&curr);
                    } else {
                        len = mathutil_vec_len(&curr);
                    }''')
    marker = '    for (i = -1; i <= 1; i++)'
    assert body.count(marker) == 1
    body = body.replace(marker, '''    LavaEmberBounds bounds = {0};
    if (local_ember_math) bounds = lava_ember_bounds(work->embers, fade, reduce_embers);

''' + marker, 1)
    marker = '                mtxa_to_mtx(sp48);\n'
    assert body.count(marker) == 1
    body = body.replace(marker, marker + '''                if (bounds.valid && !lava_ember_cell_visible(sp78, &bounds)) {
                    mtxa_from_mtx(sp78);
                    continue;
                }
''', 1)
    body = body.replace('                ember = work->embers;', '                Mtx *scratch = NULL;\n                ember = work->embers;', 1)
    body = body.replace('                    mtxa_from_mtx(sp48);\n', '', 1)
    body = body.replace('                    mtxa_tf_point(&prev, &prev);', '''                    if (local_ember_math) {
                        scratch = &sp48;
                        prev = lava_ember_view(sp48, prev);
                    } else {
                        mtxa_from_mtx(sp48);
                        mtxa_tf_point(&prev, &prev);
                    }''', 1)
    body = body.replace('                        mtxa_from_translate(&curr);',
                        '                        scratch = NULL;\n                        mtxa_from_translate(&curr);', 1)
    marker = '                    HFR_UNTAG();\n                }'
    assert body.count(marker) == 1
    body = body.replace(marker, marker + '\n                if (scratch) mtxa_from_mtx(*scratch);', 1)
    body = (body[:-1] + "    smbita_gx_lava_embers(0);\n"
            "    GXSetTevKColor_cached(0, lastColor);\n" + descriptor + "\n}")
    helper = '''/* Use the same math as mtxa_tf_point and the view frustum test.
 * The loop restores the last scratch matrix once per translated cell. */
static inline Vec lava_ember_view(const Mtx matrix, Vec p)
{
    return (Vec){
        matrix[0][0] * p.x + matrix[0][1] * p.y + matrix[0][2] * p.z + matrix[0][3],
        matrix[1][0] * p.x + matrix[1][1] * p.y + matrix[1][2] * p.z + matrix[1][3],
        matrix[2][0] * p.x + matrix[2][1] * p.y + matrix[2][2] * p.z + matrix[2][3]
    };
}

extern Vec frustumViewNormals[4];
typedef struct { Vec center, half; float radius; int valid; } LavaEmberBounds;

static LavaEmberBounds lava_ember_bounds(const struct BgLavaEmber *embers, float fade, int reduced)
{
    LavaEmberBounds bounds = {0};
    Vec min = {4096.0f, 4096.0f, 4096.0f};
    Vec max = {-4096.0f, -4096.0f, -4096.0f};
    for (int i = 0; i < 96; ++i) {
        if (reduced && (i & 1)) continue;
        const struct BgLavaEmber *ember = &embers[i];
        if (ember->alpha * fade <= 0.0f) continue;
        const Vec p = ember->pos;
        if (!(p.x >= -4096.0f && p.x <= 4096.0f && p.y >= -4096.0f && p.y <= 4096.0f &&
              p.z >= -4096.0f && p.z <= 4096.0f && ember->size >= 0.0f && ember->size < 32.0f))
            return (LavaEmberBounds){0};
        if (p.x < min.x) min.x = p.x;
        if (p.y < min.y) min.y = p.y;
        if (p.z < min.z) min.z = p.z;
        if (p.x > max.x) max.x = p.x;
        if (p.y > max.y) max.y = p.y;
        if (p.z > max.z) max.z = p.z;
        if (ember->size > bounds.radius) bounds.radius = ember->size;
        bounds.valid = 1;
    }
    if (!bounds.valid) return bounds;
    bounds.center = (Vec){(max.x + min.x) * 0.5f, (max.y + min.y) * 0.5f, (max.z + min.z) * 0.5f};
    bounds.half = (Vec){(max.x - min.x) * 0.5f, (max.y - min.y) * 0.5f, (max.z - min.z) * 0.5f};
    return bounds;
}

static inline float lava_ember_extent(const float row[4], Vec half)
{
    return __builtin_fabsf(row[0]) * half.x + __builtin_fabsf(row[1]) * half.y + __builtin_fabsf(row[2]) * half.z;
}

static inline int lava_ember_cell_visible(const Mtx matrix, const LavaEmberBounds *bounds)
{
    const Vec p = lava_ember_view(matrix, bounds->center);
    const Vec ext = {lava_ember_extent(matrix[0], bounds->half),
                     lava_ember_extent(matrix[1], bounds->half),
                     lava_ember_extent(matrix[2], bounds->half)};
    /* Pad the transformed box before rejecting so float reassociation near
     * a plane still takes the original per-ember test. */
    const float margin = 0.005f + 0.00002f * (__builtin_fabsf(p.x) + __builtin_fabsf(p.y) +
        __builtin_fabsf(p.z) + ext.x + ext.y + ext.z + __builtin_fabsf(matrix[0][3]) +
        __builtin_fabsf(matrix[1][3]) + __builtin_fabsf(matrix[2][3]));
    if (p.z - ext.z > bounds->radius + margin) return 0;
    for (unsigned i = 0; i < 4; ++i) {
        const Vec n = frustumViewNormals[i];
        const float support = __builtin_fabsf(n.x) * ext.x + __builtin_fabsf(n.y) * ext.y + __builtin_fabsf(n.z) * ext.z;
        if (p.x * n.x + p.y * n.y + p.z * n.z + support < -bounds->radius - margin) return 0;
    }
    float x = __builtin_fabsf(p.x) - ext.x - margin;
    float y = __builtin_fabsf(p.y) - ext.y - margin;
    float z = __builtin_fabsf(p.z) - ext.z - margin;
    if (x < 0.0f) x = 0.0f;
    if (y < 0.0f) y = 0.0f;
    if (z < 0.0f) z = 0.0f;
    return !(x * x + y * y + z * z > 225.0f);
}

static inline int lava_ember_visible(Vec p, float radius)
{
    if (p.z > radius) return 0;
    for (unsigned i = 0; i < 4; ++i) {
        const Vec n = frustumViewNormals[i];
        if (p.x * n.x + p.y * n.y + p.z * n.z < -radius) return 0;
    }
    return 1;
}

'''
    return ('#include "gx_scene_quality.h"\n#include "vita_load_prof.h"\nextern void smbita_gx_lava_embers(int);\n'
            'extern void smbita_gx_lava_ember_quad(const void *, const void *);\n' +
            source[:start] + helper + body + source[end:])


def batch_water_bubbles(source):
    start, _, end = function_span(source, "fn_1_853FC")
    body = source[start:end]
    setup = "    fn_1_86388();\n    mtxa_from_mtx(g_ord_tbl_stuff->matrices[0]);"
    if body.count(setup) != 1 or body.count("if (sp14.a != sp10.a)") != 1:
        raise ValueError("Review Water ambient bubble state")
    body = body.replace(setup, """    fn_1_86388();
    const unsigned quality = smbita_scene_quality_mask();
    const int batch = quality & SMBITA_BATCH_DEFERRED;
    const int reduce_bubbles = quality & SMBITA_REDUCE_DECORATIVE_EFFECTS;
    if (batch) {
        g_something_with_GX_vtx_desc(0x2A00);
        smbita_gx_lava_embers(2);
    }
    mtxa_from_mtx(g_ord_tbl_stuff->matrices[0]);""")
    body = body.replace("                    alpha = p->alpha;",
                        "                    if (reduce_bubbles && (n & 1)) continue;\n"
                        "                    alpha = p->alpha;", 1)
    body = body.replace("if (sp14.a != sp10.a)", "if (!batch && sp14.a != sp10.a)")
    for i in range(4):
        pos = f"GXPosition3f32(quad[{i}].x, quad[{i}].y, quad[{i}].z);"
        if body.count(pos) != 1:
            raise ValueError("Review Water ambient bubble quad")
        body = body.replace(pos, pos + "\n                    if (batch) GXColor4u8(255, 255, 255, sp10.a);")
    body = body[:-1] + """    if (batch) {
        smbita_gx_lava_embers(0);
        GXSetTevKColor_cached(0, sp10);
        g_something_with_GX_vtx_desc(0x2200);
    }
}"""
    # The initial colour survives an empty loop and is restored after a batch.
    body = body.replace("    fn_1_86388();\n    const int batch", "    fn_1_86388();\n    sp10 = sp14;\n    const int batch")
    return ('#include "gx_scene_quality.h"\nextern void smbita_gx_lava_embers(int);\n' +
            source[:start] + body + source[end:])


def adapt_water_surface(source):
    start, _, end = function_span(source, "fn_1_835D0")
    body = source[start:end]
    bind = "    GXLoadTexObj_cached(work->surfaceIndTex, sp28.texMapId + 1);"
    second_uv = '    mtxa_from_identity();\n    mtxa_rotate_x(0x4000);\n    mtxa_rotate_y(0x400);'
    primary_texgen = '    tex_coord_gen(sp28.texCoordId, 1, 0, sp28.texMtxId);'
    second_texgen = '    tex_coord_gen(sp28.texCoordId + 1, 1, 0, sp28.texMtxId + 3);'
    for anchor in (bind, second_uv, primary_texgen, second_texgen):
        if body.count(anchor) != 1:
            raise ValueError("Review Water surface indirect matrix and texgen boundaries")
    body = body.replace(bind, '''    const int simple = smbita_scene_quality_mask() & SMBITA_CHEAP_LIQUID;
    if (!simple) GXLoadTexObj_cached(work->surfaceIndTex, sp28.texMapId + 1);''')
    begin = body.index(second_uv)
    finish = body.index('    mtxa_pop();', begin)
    matrix = body[begin:finish]
    body = body[:begin] + '    if (!simple) {\n' + ''.join('    ' + s for s in matrix.splitlines(True)) + '    }\n' + body[finish:]
    begin = body.index('    sp10[0][0] = 0.2f;')
    finish = body.index('    g_GXSetTevOrder_wrapper(', begin)
    indirect = body[begin:finish]
    body = body[:begin] + '''
    if (simple) {
        tex_coord_gen(sp28.texCoordId, 1, 0, sp28.texMtxId);
        g_GXSetTevIndirect_zero_if_different(sp28.tevStage);
        smbita_note_water_surface();
    } else {
''' + ''.join('    ' + s for s in indirect.splitlines(True)) + '    }\n' + body[finish:]
    body = body.replace('    sp28.tevIndStage++;\n    sp28.texCoordId += 2;\n    sp28.texMtxId += 6;\n'
                        '    sp28.texMapId += 2;\n    sp28.unk1C++;', '''    sp28.texCoordId++;
    sp28.texMtxId += 3;
    sp28.texMapId++;
    if (!simple) {
        sp28.tevIndStage++;
        sp28.texCoordId++;
        sp28.texMtxId += 3;
        sp28.texMapId++;
        sp28.unk1C++;
    }''')
    return 'extern void smbita_note_water_surface(void);\n' + source[:start] + body + source[end:]


def adapt_lava_surface(source):
    # The fountain uses the same two phase samples for all three transforms.
    phase = '            mtxa_scale_s(1.15f + 0.15f * (math_sin(vtx->angle1) + math_sin(vtx->angle2)));'
    assert source.count(phase) == 1
    pos = source.index(phase)
    end = source.index('            mtxa_to_mtx(*out);', pos)
    snippet = source[pos:end]
    for i in (1, 2):
        assert snippet.count(f'math_sin(vtx->angle{i})') == 3
        snippet = snippet.replace(f'math_sin(vtx->angle{i})', f'phase{i}')
    source = source[:pos] + '''            const float phase1 = math_sin(vtx->angle1);
            const float phase2 = math_sin(vtx->angle2);
''' + snippet + source[end:]
    start, _, end = function_span(source, 'fn_1_8010C')
    # Identical matrix and selector were loaded just before the branch.
    duplicate = '''        mtxa_push();
        mtxa_from_translate_xyz(0.0f, scroll->texY2, 0.0f);
        GXLoadTexMtxImm(mtxa->mtxA, sp28.texMtxId, 1);
        mtxa_pop();
'''
    assert source[start:end].count(duplicate) == 2
    source = source[:start] + source[start:end].replace(duplicate, '') + source[end:]
    start, _, end = function_span(source, "bg_lava_disp")
    body = source[start:end]
    draw = "                    avdisp_draw_model_unculled_sort_never(gma);"
    if body.count(draw) != 1:
        raise ValueError("Review Lava decorative scroll draw boundary")
    body = body.replace(draw, '''                    unsigned previous_liquid = smbita_distant_liquid;
                    smbita_distant_liquid = !!(smbita_scene_quality_mask() & SMBITA_CHEAP_LIQUID);
                    avdisp_draw_model_unculled_sort_never(gma);
                    smbita_distant_liquid = previous_liquid;''')
    first = "    mask = g_smth_with_challenge_mode_var_and_3p();"
    assert body.count(first) == 1 and body.rstrip().endswith("}")
    body = body.replace(first, "    smbita_lava_wave_active = LAVA_DRAW_SETUP;\n" + first, 1)
    for call, source_id in (("fn_1_82204(work, mask);", "LAVA_DRAW_FOUNTAIN"),
                            ("fn_1_82CDC(work, mask);", "LAVA_DRAW_FIRE"),
                            ("bg_disp_base();", "LAVA_DRAW_BASE")):
        if body.count(call) != 1:
            raise ValueError("Review Lava producer boundaries")
        body = body.replace(f"    {call}", f"    smbita_lava_wave_active = {source_id};\n    {call}")
    body = body.replace("    bg_disp_base();", "    bg_disp_base();\n    smbita_lava_wave_active = LAVA_DRAW_SCROLL;")
    tail = body.rfind("}")
    body = body[:tail] + "    smbita_lava_wave_active = 0;\n" + body[tail:]
    source = source[:start] + body + source[end:]
    start, _, end = function_span(source, 'fn_1_82DE4')
    body = source[start:end]
    body = body.replace('    mtxa_from_mtx(node->mtx);', '''    smbita_lava_fire_scope = smbita_core0_feature(SMBITA_CORE0_ORDERED_ITEMS);
    mtxa_from_mtx(node->mtx);''', 1)
    body = body.replace('    avdisp_set_z_mode(1, 3, 1);', '''    avdisp_set_z_mode(1, 3, 1);
    smbita_lava_fire_scope = 0;''', 1)
    return ('#include "vita_load_prof.h"\nextern unsigned smbita_distant_liquid;\n'
            'unsigned smbita_lava_wave_active, smbita_lava_fire_scope;\n' +
            source[:start] + body + source[end:])


def adapt(source, unit):
    replacement = "render_end_frame(); /* Preserve GX order without a zero-area state-latch draw. */"
    text, replaced = LATCH_DRAW.subn(replacement, source)
    if replaced != EXPECTED.get(unit, 0) or re.search(BEGIN, text):
        raise ValueError(f"Review the GX state-latch draw in {unit}")
    if unit == "bg_lava":
        text = adapt_lava_surface(batch_lava_embers(text))
    if unit == "bg_wat2":
        text = adapt_water_surface(batch_water_bubbles(text))
        start, _, end = function_span(text, 'bg_wat2_disp')
        body = text[start:end]
        for call in ('fn_1_83520(work)', 'fn_1_85284(work)', 'fn_1_897C8(work)',
                     'fn_1_84124(work)', 'fn_1_88AA4(work)', 'bg_disp_base()'):
            if body.count(call + ';') != 1:
                raise ValueError('Review Water stream source ' + call)
            body = body.replace(call + ';', f'SMBITA_WATER_DRAW({call.split("(")[0]}, {call});')
        text = '''#include "vita_load_prof.h"
#define SMBITA_WATER_DRAW(name, call) do { \\
    if (smbita_water_stream_sample()) { \\
        SmbitaWaterSource previous = smbita_water_stream_source; \\
        smbita_water_stream_source = (SmbitaWaterSource){#name, 0}; \\
        call; \\
        smbita_water_stream_source = previous; \\
    } else { call; } \\
} while (0)
''' + text[:start] + body + text[end:]
    if unit in BACKGROUND_MODELS:
        def mark(match):
            indent = match["indent"]
            return (f"{indent}do {{\n"
                    f"{indent}    smbita_scene_mark_background({match['model']});\n"
                    f"{indent}    {match['draw']}\n"
                    f"{indent}}} while (0);")

        text, count = MODEL_DRAW.subn(mark, text)
        if count != BACKGROUND_MODELS[unit]:
            raise ValueError(f"Review background model ownership in {unit}")
        text = ("struct GMAModel;\nextern void smbita_scene_mark_background(const struct GMAModel *);\n"
                + text)
    if unit == "bg_wat2":
        for name, cloth, count in (('fn_1_88BC8', 'sail', 2), ('fn_1_897C8', 'rope', 1)):
            start, _, end = function_span(text, name)
            body = text[start:end]
            draw = 'avdisp_draw_model_unculled_sort_never(gma);'
            if body.count(draw) != count:
                raise ValueError('Review Water pose owner ' + name)
            body = body.replace(draw, f'SMBITA_WATER_POSE(gma, {cloth}, {draw[:-1]});')
            text = text[:start] + body + text[end:]
        text = r'''struct GMAModel;
extern void smbita_water_bind_pose(const struct GMAModel *, const void *);
#define SMBITA_WATER_POSE(model, cloth, call) do { \
    smbita_water_bind_pose(model, cloth); \
    call; \
    smbita_water_bind_pose(NULL, NULL); \
} while (0)
''' + text
    return "extern void render_end_frame(void);\n" + text

def adapt_core(source):
    marker = "        d.tc_serial = s_tc_serial;"
    # Only the normal GX flush receives ember vertices. Cached GMA draws
    # retain their original combiner regardless of other rendering scopes.
    boundary = source.index("static void gx_flush_batch_impl(GxCore* gl) {")
    before = source[:boundary]
    after = source[boundary:]
    if marker not in after:
        raise ValueError("Review Lava ember GX constant scope")
    after = after.replace(marker, marker + r'''
        if (s_smbita_lava_embers) {
            static GxTevConsts ember_tev;
            ember_tev = s_tevc;
            ember_tev.cin[0][2] = 10; /* GX_CC_RASC in place of GX_CC_KONST */
            ember_tev.ord[0][2] = 1;
            ember_tev.ord[0][3] &= 255; /* Keep texture swap, use RGBA vertex color. */
            if (s_smbita_lava_embers == 2) {
                if (smbita_water_uses_k0_alpha())
                    ember_tev.ain[0][2] = 5; /* GX_CA_RASA in place of K0_A */
                ember_tev.ain[1][3] = 5;
                ember_tev.ord[1][2] = 1;
                ember_tev.ord[1][3] &= 255;
            }
            for (unsigned i = 0; i < 2; ++i) {
                ember_tev.chan[i][0] = 0;
                ember_tev.chan[i][1] = 1; /* unlit vertex color */
            }
            d.tc = &ember_tev;
            d.tc_serial = ++s_tc_serial;
        }''', 1)
    return "static int s_smbita_lava_embers;\nstatic int smbita_water_uses_k0_alpha(void);\n" + before + after + r'''
static int smbita_water_uses_k0_alpha(void) { return s_gx.kasel[0] == 0x1C; }
void smbita_gx_lava_embers(int enabled) {
    if (!g_core || s_smbita_lava_embers == enabled) return;
    gx_flush_pending(g_core);
    s_smbita_lava_embers = enabled;
}

void smbita_gx_lava_ember_quad(const void *positions, const void *rgba) {
    GxCore *gl = g_core;
    if (!gl) return;
    core_begin(gl, 0x80, 0, 4);
#ifdef __vita__
    smbita_dl_attach_arena(gl, 256);
#endif
    float *vertex = smbita_gx_dl_alloc(4, 1, NULL);
    if (!vertex) return;
    const uint8_t *color = rgba;
    const float normalized[4] = {color[0] / 255.0f, color[1] / 255.0f,
                                 color[2] / 255.0f, color[3] / 255.0f};
    const unsigned char *position = positions;
    static const float normal[3] = {0, 0, 1};
    static const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (unsigned i = 0; i < 4; ++i, vertex += 16, position += 3 * sizeof(float)) {
        memcpy(vertex, position, 3 * sizeof(float));
        memcpy(vertex + 3, normal, sizeof normal);
        memcpy(vertex + 6, normalized, sizeof normalized);
        memcpy(vertex + 10, uv[i], sizeof uv[i]);
        memset(vertex + 12, 0, 4 * sizeof(float));
    }
}
'''


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = adapt(args.source.read_text(), args.source.stem)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(result)
