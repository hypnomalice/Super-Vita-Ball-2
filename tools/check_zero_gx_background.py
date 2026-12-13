#!/usr/bin/env python3
"""Exercise the Zero-GX sampler routing, capture boundaries and merge order."""

import argparse
import re
from pathlib import Path

from adapt_degenerate_gx import BACKGROUND_MODELS, EXPECTED, adapt
from adapt_scene_packets import CORE, adapt_avdisp
from check_cached_draws import ROOT, compile_run
from check_draw_reuse import function


def check(pc, decomp, out):
    out.mkdir(parents=True, exist_ok=True)
    zgx_source = (ROOT / "src/gx_zero_gx.inc").read_text()
    backend = (ROOT / "src/gx_gxm.c").read_text()
    gx_header = (pc / "src/render/gx_gpu.h").read_text()
    shim = adapt_avdisp((pc / "src/game/shim/avdisp_shim.c").read_text())
    for unit in EXPECTED.keys() | BACKGROUND_MODELS.keys():
        original = (decomp / "src/main_loop" / f"{unit}.c").read_text()
        updated = adapt(original, unit)
        assert original.count("GXBegin(") - updated.count("GXBegin(") == EXPECTED.get(unit, 0)
        assert updated.count("smbita_scene_mark_background(") == (
            BACKGROUND_MODELS[unit] + 1 if unit in BACKGROUND_MODELS else 0
        )
    for replay in ("smbita_gxm_rt_shape(", "smbita_gxm_zgx_replay(", "smbita_gxm_zgx_model_replay("):
        at = shim.index(replay)
        begin = shim.rindex("render_end_frame();", 0, at)
        assert "bind_shape_material(" not in shim[begin:at]
        assert "draw_shape(" not in shim[begin:at]
    culled_draw = backend.split("if (!actor_reference && !static_draw_visible(d)) {", 1)[1].split("return;", 1)[0]
    assert "if (zgx.capturing) zgx.capturing->failed = 1;" in culled_draw
    assert "particle_path || zgx.capturing || actor_reference ?" in backend
    declarations = zgx_source[zgx_source.index("enum {"):zgx_source.index("extern int smbita_gx_sync_live_state")]
    primitive = re.search(r"enum \{ GXD_TRIANGLES[^}]*\};", gx_header)[0]
    code = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct {uint32_t words[4];} SceGxmTexture;
typedef struct VertEntry VertEntry;
typedef struct FragEntry FragEntry;
typedef struct GxmTexture GxmTexture;
typedef struct GXTexObj GXTexObj;
typedef struct SceGxmFragmentProgram SceGxmFragmentProgram;
typedef struct {int current_tex_coord_gen[8];} GxCore;
static GxCore *g_core;
""" + primitive + declarations
    code += r"""
#define DIAG_OFF 0
#define DIAG_NO_MENU_DIM 1
#define GXM_INDEX_VERTICES 65536u
typedef struct {int acmp[4];} GxDrawConsts;
typedef int GxTevConsts;
static GxDrawConsts constants;
static struct {int ready, depth_cmp, depth_func, depth_upd; unsigned static_vbo_generation, blend_key;} gxm;
static struct {int trace_current, mask_menu_dim_color, mode;} diagnostic;
static int smbita_gx_sync_live_state(const GxDrawConsts **dc, const GxTevConsts **tc,
                                     int lights,int fog,uint8_t *type) {
    *type=0;
    *dc=&constants;
    return 1;
}
static unsigned zgx_current_render_policy(void) {return 0;}
static unsigned char static_vbo[4096];
static int alloc_disabled;
static int rt_enabled;
static void rt_zgx_finish_capture(void) {}
static unsigned flushes;
static int texture_changed;
static void *smbita_gxm_alloc_static_vbo(size_t bytes) {
    assert(bytes<=sizeof static_vbo);
    return alloc_disabled?NULL:static_vbo;
}
static void render_end_frame(void) {
    ++flushes;
    if(texture_changed)zgx.capturing=NULL;
    else ++zgx.capturing->draw_count;
}
static ZeroGxEntry *zgx_find(const void *shape,int depth,unsigned mode,uint8_t fog,uint32_t blend) {
    return (ZeroGxEntry *)shape;
}
"""
    names = ("smbita_gxm_zgx_capture_end", "zgx_texture_matrix", "zgx_model_find",
             "zgx_model_alloc", "zgx_draws_mergeable", "zgx_merge_run_end",
             "smbita_gxm_zgx_model_try_build")
    code += "\n".join(function(zgx_source, name) for name in names)
    code += "\n" + function(CORE, "smbita_gx_zgx_matrix_mask")
    code += "\n" + function(CORE, "smbita_gx_zgx_texmtx2_mask")
    owner = (ROOT / "src/gx_scene_packets.h").read_text()
    code += r"""
struct GMAModel {int unused;};
static unsigned invalidations;
static void smbita_scene_cache_invalidate(void) {++invalidations;}
"""
    code += owner[owner.index("int g_smbita_actor_reference;"):
                  owner.index("enum { SCENE_MODELS")]
    code += owner[owner.index("static const struct GMAModel *s_scene_loaded"):
                  owner.index("void smbita_scene_cache_invalidate(void) {")]
    threaded = (ROOT / 'src/gx_gxm_thread.inc').read_text()
    code += threaded[threaded.index('enum { RT_ZGX_WAYS'):threaded.index('static inline unsigned rt_zgx_slot')]
    code += function(threaded, 'rt_zgx_slot')
    code += r"""
int main(void) {
    for (unsigned base = 0; base < ZGX_SLOTS; base += RT_ZGX_WAYS) {
        for (unsigned shape = 0; shape < 128; ++shape) {
            unsigned seen[RT_ZGX_WAYS*2];
            for (unsigned probe = 0; probe < RT_ZGX_WAYS*2; ++probe) {
                unsigned slot = rt_zgx_slot(base, probe, (const void *)(uintptr_t)(4u * shape));
                assert(slot < ZGX_SLOTS);
                if (probe < RT_ZGX_WAYS) assert(slot == base+probe);
                for (unsigned j = 0; j < probe; ++j) assert(seen[j] != slot);
                seen[probe] = slot;
            }
        }
    }
    GxCore gx={.current_tex_coord_gen={60,36,30,36,36}};
    assert(!smbita_gx_zgx_texmtx2_mask());
    g_core=&gx;
    assert(smbita_gx_zgx_texmtx2_mask()==10);
    gx.current_tex_coord_gen[2]=45;
    assert(smbita_gx_zgx_matrix_mask(45)==4);
    assert(smbita_gx_zgx_texmtx2_mask()==10);
    float scroll[16]={1};
    ZeroGxDraw a={.prim=GXD_TRIANGLES,.nverts=3,.texmtx_mask=15,.scroll_texmtx_mask=10};
    assert(zgx_texture_matrix(&a,0,scroll)==a.texmtx[0]);
    assert(zgx_texture_matrix(&a,1,scroll)==scroll);
    assert(zgx_texture_matrix(&a,2,scroll)==a.texmtx[2]);
    assert(zgx_texture_matrix(&a,3,scroll)==scroll);
    assert(zgx_texture_matrix(&a,3,NULL)==a.texmtx[3]);
    unsigned char first[64*3]={1}, second[64*4]={2}, third[64*3]={3};
    a.vbo=first;
    gxm.ready=1;
    float ambient[3]={0};
    ZeroGxEntry entries[3]={0};
    for(unsigned i=0;i<3;++i) {
        entries[i].ready=1;
        entries[i].draw_count=1;
        entries[i].draws[0]=a;
    }
    entries[1].draws[0].vbo=second;
    entries[1].draws[0].nverts=4;
    entries[1].draws[0].scroll_texmtx_mask=1;
    entries[2].draws[0].vbo=third;
    const void *shapes[]={&entries[0],&entries[1],&entries[2]};
    smbita_gxm_zgx_model_try_build(&a,shapes,3,ambient,0,0,0,0);
    assert(zgx.model_pool_used==3);
    assert(zgx.model_pool[0].vbo==first && zgx.model_pool[1].vbo==second &&
           zgx.model_pool[2].vbo==third);
    entries[1].draws[0].scroll_texmtx_mask=10;
    smbita_gxm_zgx_model_try_build(&gx,shapes,3,ambient,0,0,0,0);
    const ZeroGxDraw *merged=&zgx.model_pool[3];
    assert(zgx.model_pool_used==4 && merged->vbo==static_vbo && merged->nverts==9);
    assert(static_vbo[0]==1 && static_vbo[3*64]==2 && static_vbo[6*64]==3);
    alloc_disabled=1;
    smbita_gxm_zgx_model_try_build(&ambient,shapes,3,ambient,0,0,0,0);
    assert(zgx.model_pool_used==7 && zgx.model_pool[4].vbo==first &&
           zgx.model_pool[5].vbo==second && zgx.model_pool[6].vbo==third);
    constants.acmp[3]=1;
    smbita_gxm_zgx_model_try_build(&ambient,shapes,3,ambient,0,0,0,0);
    assert(zgx.model_pool_used==7);
    ZeroGxEntry capture={.shape=&a};
    zgx.capturing=&capture;
    smbita_gxm_zgx_capture_end();
    assert(!zgx.capturing && capture.ready && capture.draw_count==1 && flushes==1);
    capture.ready=0;capture.failed=1;zgx.capturing=&capture;
    smbita_gxm_zgx_capture_end();
    assert(!zgx.capturing && !capture.ready && !capture.shape && flushes==1);
    capture.failed=0;texture_changed=1;zgx.capturing=&capture;
    smbita_gxm_zgx_capture_end();
    assert(!zgx.capturing && !capture.ready && flushes==2);
    struct GMAModel background, stage;
    smbita_scene_model_register(&background);
    smbita_scene_model_register(&stage);
    assert(smbita_scene_model_can_cache(&background) && smbita_scene_model_can_cache(&stage));
    assert(!smbita_scene_actor_scope(1) && !smbita_scene_model_can_cache(&stage));
    assert(smbita_scene_actor_scope(0) && smbita_scene_model_can_cache(&stage));
    smbita_scene_mark_background(&background);
    smbita_scene_model_register(&background);
    assert(!smbita_scene_model_can_cache(&background) && smbita_scene_model_can_cache(&stage));
    smbita_scene_model_forget(&background);
    assert(invalidations==1 && !smbita_scene_model_can_cache(&background));
    smbita_scene_model_register(&background);
    assert(smbita_scene_model_can_cache(&background));
    puts("Zero-GX: verified nonzero scroll slots, A/B/A draw order, adjacent merging, VBO fallback and complete captures");
    puts("Jungle/Water: background ownership survives deferred draws and is cleared on unload. Five zero-area state latches removed.");
}
"""
    compile_run(out, "zero-gx-background", code)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path)
    parser.add_argument("decomp", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    check(args.pc, args.decomp, args.output)
