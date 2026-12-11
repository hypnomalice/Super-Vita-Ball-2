#!/usr/bin/env python3
"""Adapt sel_ngc_bg.c so g_draw_menu_bg_overlay dims/tints the live 3D menu
background directly with multiplicative blending instead of GXCopyTex.

On Vita's tiled SGX543 GPU, mid-frame GXCopyTex requires ending/restarting the
GXM scene (which clears tile memory to white) or returning an empty texture
(which draws solid black over the live 3D Jungle background). Multiplicative
blending (SRC=ZERO, DST=SRCCLR) computes fb * lerp(1, color.rgb, color.a) in a
single 4-vertex pass while still resetting depth to -10000.0f.
"""

import pathlib
import sys

OLD = """void g_draw_menu_bg_overlay(GXColor *color, int texFmt)
{
    GXTexObj texObj;
    float viewport[6];
    float proj[7];
    int left;
    int top;
    int width;
    int height;
    int halfWidth;
    int halfHeight;
    int tevStage;
    int texCoord;
    float invSx;
    float invSy;
    float x1;
    float x2;
    float y1;
    float y2;

    GXGetViewportv(viewport);
    left = viewport[0];
    top = viewport[1];
    width = viewport[2];
    height = viewport[3];
    halfWidth = width >> 1;
    halfHeight = height >> 1;
    GXSetTexCopySrc_cached(left, top, width, height);
    GXSetTexCopyDst_cached(halfWidth, halfHeight, texFmt, 1);
    GXCopyTex(lbl_801988E0, 0);
    GXInitTexObj(&texObj, lbl_801988E0, halfWidth, halfHeight, texFmt, 0, 0, 0);
    GXInvalidateTexAll();
    GXLoadTexObj_cached(&texObj, 0);
    g_something_with_GX_vtx_desc(0x2200);
    GXSetBlendMode_cached(1, 4, 5, 0);
    GXSetZMode_cached(1, 7, 1);
    g_something_with_raster_state(0);
    GXSetCullMode_cached(0);
    GXSetTevKColor_cached(0, *color);

    tevStage = 0;
    texCoord = 0;
    GXSetTexCoordGen2_cached(texCoord, 1, 4, 0x3C, 0, 0x7D);
    g_GXSetTevOrder_wrapper(tevStage, texCoord, 0, 0xFF);
    GXSetTevKColorSel_cached(tevStage, 0xC);
    GXSetTevKAlphaSel_cached(tevStage, 0x1C);
    GXSetTevColorIn_cached(tevStage, 0xF, 0xE, 8, 0xF);
    GXSetTevColorOp_cached(tevStage, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn_cached(tevStage, 7, 7, 7, 6);
    GXSetTevAlphaOp_cached(tevStage, 0, 0, 0, 1, 0);
    g_GXSetTevIndirect_zero_if_different(tevStage);
    tevStage++;
    texCoord++;
    GXSetNumTevStages_cached(tevStage);
    GXSetNumTexGens_cached(texCoord);
    GXSetNumIndStages_cached(0);
    GXSetNumChans_cached(0);

    mtxa_push();
    mtxa_from_identity();
    GXLoadPosMtxImm(mtxa->mtxA, 0);
    mtxa_pop();

    GXGetProjectionv(proj);
    invSx = 1.0f / proj[1];
    invSy = 1.0f / proj[3];
    x1 = -10000.0f * (-1.0f - proj[2]) * invSx;
    x2 = -10000.0f * (1.0f - proj[2]) * invSx;
    y1 = -10000.0f * (-1.0f - proj[4]) * invSy;
    y2 = -10000.0f * (1.0f - proj[4]) * invSy;
    GXBegin(0x80, 0, 4);  /* GX_QUADS, GX_VTXFMT0 */
    GXPosition3f32(x1, y1, -10000.0f);
    GXTexCoord2f32(1.0f, 0.0f);
    GXPosition3f32(x2, y1, -10000.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(x2, y2, -10000.0f);
    GXTexCoord2f32(0.0f, 1.0f);
    GXPosition3f32(x1, y2, -10000.0f);
    GXTexCoord2f32(1.0f, 1.0f);
    GXEnd();
}"""

NEW = """extern void smbita_gxm_diagnostic_dim_quad(int active) __attribute__((weak));

void g_draw_menu_bg_overlay(GXColor *color, int texFmt)
{
    float proj[7];
    GXColor eff;
    float invSx;
    float invSy;
    float x1;
    float x2;
    float y1;
    float y2;
    (void)texFmt;

    {
        int avg = ((int)color->r + (int)color->g + (int)color->b) / 3;
        int dim = ((255 - avg) * (int)color->a) / 255;
        if (dim < 0) dim = 0;
        if (dim > 255) dim = 255;
        eff.r = 0;
        eff.g = 0;
        eff.b = 0;
        eff.a = (u8)dim;
    }

    g_something_with_GX_vtx_desc(0x2200);
    GXSetBlendMode_cached(1, 4, 5, 0); /* Standard SRC_ALPHA, INV_SRC_ALPHA (avoids SGX543 UCHAR4 SRC_COLOR bug) */
    GXSetZMode_cached(1, 7, 1);        /* GX_ALWAYS + Z-write resets depth to far plane */
    g_something_with_raster_state(0);
    GXSetCullMode_cached(0);
    GXSetTevKColor_cached(0, eff);

    g_GXSetTevOrder_wrapper(0, 0xFF, 0xFF, 0xFF);
    GXSetTevKColorSel_cached(0, 0xC);
    GXSetTevKAlphaSel_cached(0, 0x1C);
    GXSetTevColorIn_cached(0, 0xF, 0xF, 0xF, 0xE); /* KONST */
    GXSetTevColorOp_cached(0, 0, 0, 0, 1, 0);
    GXSetTevAlphaIn_cached(0, 7, 7, 7, 6);         /* KONST_A */
    GXSetTevAlphaOp_cached(0, 0, 0, 0, 1, 0);
    g_GXSetTevIndirect_zero_if_different(0);
    GXSetNumTevStages_cached(1);
    GXSetNumTexGens_cached(0);
    GXSetNumIndStages_cached(0);
    GXSetNumChans_cached(0);

    mtxa_push();
    mtxa_from_identity();
    GXLoadPosMtxImm(mtxa->mtxA, 0);
    mtxa_pop();

    GXGetProjectionv(proj);
    invSx = 1.0f / proj[1];
    invSy = 1.0f / proj[3];
    x1 = -10000.0f * (-1.0f - proj[2]) * invSx;
    x2 = -10000.0f * (1.0f - proj[2]) * invSx;
    y1 = -10000.0f * (-1.0f - proj[4]) * invSy;
    y2 = -10000.0f * (1.0f - proj[4]) * invSy;
    if (smbita_gxm_diagnostic_dim_quad) smbita_gxm_diagnostic_dim_quad(1);
    GXBegin(0x80, 0, 4);  /* GX_QUADS, GX_VTXFMT0 */
    GXPosition3f32(x1, y1, -10000.0f);
    GXTexCoord2f32(1.0f, 0.0f);
    GXPosition3f32(x2, y1, -10000.0f);
    GXTexCoord2f32(0.0f, 0.0f);
    GXPosition3f32(x2, y2, -10000.0f);
    GXTexCoord2f32(0.0f, 1.0f);
    GXPosition3f32(x1, y2, -10000.0f);
    GXTexCoord2f32(1.0f, 1.0f);
    GXEnd();
    if (smbita_gxm_diagnostic_dim_quad) smbita_gxm_diagnostic_dim_quad(0);
}"""


def main() -> int:
    if len(sys.argv) != 3:
        sys.stderr.write("usage: adapt_sel_ngc_bg.py <in.c> <out.c>\n")
        return 2
    src = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8")
    if OLD not in src:
        sys.stderr.write("adapt_sel_ngc_bg.py: target g_draw_menu_bg_overlay not found\n")
        return 1
    out = pathlib.Path(sys.argv[2])
    out.parent.mkdir(parents=True, exist_ok=True)
    src = src.replace(OLD, NEW, 1)
    declaration = "void menu_draw_background(void)\n"
    world_start = "    camera_apply_viewport_if_changed(0);\n"
    overlay_draw = "    g_draw_menu_bg_overlay(&color, (g_menu_color_overlay_timer < 16) ? 4 : 1);\n"
    if any(src.count(marker) != 1 for marker in (declaration, world_start, overlay_draw)):
        sys.stderr.write("adapt_sel_ngc_bg.py: menu draw boundaries are missing or ambiguous\n")
        return 1
    src = src.replace(declaration,
        "extern void smbita_gxm_diagnostic_menu_pass(unsigned pass) __attribute__((weak));\n\n" + declaration)
    src = src.replace(world_start,
        "    if (smbita_gxm_diagnostic_menu_pass) smbita_gxm_diagnostic_menu_pass(1);\n" + world_start)
    src = src.replace(overlay_draw,
        "    if (smbita_gxm_diagnostic_menu_pass) smbita_gxm_diagnostic_menu_pass(2);\n" + overlay_draw +
        "    if (smbita_gxm_diagnostic_menu_pass) smbita_gxm_diagnostic_menu_pass(0);\n")
    out.write_text(src, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
