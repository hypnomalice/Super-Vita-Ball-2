#!/usr/bin/env python3
"""Exercise the GXM backend's index-count policy without a Vita."""

import argparse
import re
from pathlib import Path

from check_cached_draws import compile_run

ROOT = Path(__file__).resolve().parents[1]


def check(pc, out):
    out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "src/gx_gxm.c").read_text()
    primitives = (pc / "src/render/gx_gpu.h").read_text()
    limit = re.search(r"^#define GXM_INDEX_VERTICES .+$", source, re.M)[0]
    enum = re.search(r"enum \{ GXD_TRIANGLES[^}]+\};", primitives)[0]
    body = source[source.index("static unsigned gxm_draw_index_count("):
                  source.index("static void submit_draw_with_blob(")]
    submit = source[source.index("static void submit_draw_with_blob("):
                    source.index("static void submit_draw(")]
    assert submit.index("if (!index_count)") < submit.index("sceGxmSetCullMode(")
    assert submit.index("sceGxmDraw(gxm.ctx, type") < submit.index("if (restore_cull)")
    assert submit.index("if (restore_cull)") < submit.index('gxm_fail("sceGxmDraw", rc)')
    compile_run(out, "gxm-draw-counts", f"""
#include <assert.h>
#include <limits.h>
#include <stdio.h>
{limit}
{enum}
typedef enum {{
    SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,
    SCE_GXM_PRIMITIVE_TRIANGLE_FAN, SCE_GXM_PRIMITIVE_POINTS
}} SceGxmPrimitiveType;
{body}
""" + r"""
int main(void) {
    const unsigned verts[] = {0, 1, 2, 3, 4, 8, 65535, 65536, 65537, UINT_MAX};
    const struct {
        int prim;
        SceGxmPrimitiveType type;
        unsigned counts[10];
    } cases[] = {
        {GXD_TRIANGLES, SCE_GXM_PRIMITIVE_TRIANGLES,      {0,0,0,3,3, 6,65535,65535,65535,65535}},
        {GXD_QUADS,    SCE_GXM_PRIMITIVE_TRIANGLES,      {0,0,0,0,6,12,98298,98304,98304,98304}},
        {GXD_TRISTRIP, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, {0,0,0,3,4, 8,65535,65536,65536,65536}},
        {GXD_TRIFAN,   SCE_GXM_PRIMITIVE_TRIANGLE_FAN,   {0,0,0,3,4, 8,65535,65536,65536,65536}},
        {GXD_POINTS,   SCE_GXM_PRIMITIVE_POINTS,        {0,1,2,3,4, 8,65535,65536,65536,65536}},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        for (unsigned j = 0; j < sizeof verts / sizeof verts[0]; ++j) {
            SceGxmPrimitiveType type;
            unsigned used;
            unsigned count = gxm_draw_index_count(cases[i].prim, verts[j], &type, &used);
            assert(count == cases[i].counts[j] && type == cases[i].type);
            if (count) {
                assert(used <= verts[j] && used <= GXM_INDEX_VERTICES);
                assert(used == (cases[i].prim == GXD_QUADS ? count / 6 * 4 : count));
            }
        }
    }
    unsigned used;
    SceGxmPrimitiveType type;
    assert(gxm_draw_index_count(-1, 8, &type, &used) == 0);
    puts("PASS: 50 GXM draw counts, both index-table limits, and cull/error handling order");
}
""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    check(args.pc, args.out)
