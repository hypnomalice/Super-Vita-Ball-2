#!/usr/bin/env python3
"""Emit complete UI quads in one owner call, preserving state and draw order."""
import argparse,re
from pathlib import Path
from adapt_gx_state_guards import function_span

CORE=r'''
#ifdef __vita__
#include "gx_ui_quad.h"
extern int smbita_rt_ui_quad(const SmbitaUiQuad *) __attribute__((weak));

static int smbita_ui_quad_direct(GxCore *gl, const float position[4][2],
                                const float uv[4][2], float z) {
    if (!smbita_core0_feature(1024u) || !smbita_rt_ui_quad || gl->vertex_count || !gl->rect_buffer ||
        gl->projection_type != 1 || !gl->ui_tev || !gl->bound_textures[0] ||
        gl->current_tex_coord_gen[0] != 60 || s_tg_src[0] != 4 ||
        g_mtx_trace > 0 || g_glyph_trace > 0)
        return 0;

    smbita_build_view_matrices(gl);
    SmbitaUiQuad quad;
    memcpy(quad.state.proj, s_dc.proj, sizeof quad.state.proj);
    memcpy(quad.state.mv, s_dc.mv, sizeof quad.state.mv);
    memcpy(quad.state.tev_c0, gl->tev_c0, sizeof quad.state.tev_c0);
    memcpy(quad.state.tev_c1, gl->tev_c1, sizeof quad.state.tev_c1);
    quad.state.acmp[0] = gl->current_alpha_compare ? gl->current_alpha_comp0 : 7;
    quad.state.acmp[1] = gl->current_alpha_compare ? gl->current_alpha_comp1 : 7;
    quad.state.acmp[2] = gl->current_alpha_op;
    quad.state.acmp[3] = gl->current_alpha_ref0 | (gl->current_alpha_ref1 << 8);
    quad.state.efb_scale[0] = OUT_SX;
    quad.state.efb_scale[1] = OUT_SY;
    memcpy(quad.position, position, sizeof quad.position);
    memcpy(quad.uv, uv, sizeof quad.uv);
    quad.z = z;
    return smbita_rt_ui_quad(&quad);
}
#endif

/* Same CPU-owned vertices and batching as the scalar GX calls. No GPU memory
 * or shader interface changes; every position/default/UV is freshly written. */
void smbita_gx_ui_quad(const float position[4][2],const float uv[4][2],float z) {
    GxCore *gl=g_core;
    if(!gl) return;
#ifdef __vita__
    const uint64_t hud_start = smbita_hud_probe_clock();
    if (smbita_ui_quad_direct(gl, position, uv, z)) {
        if (hud_start) smbita_hud_probe_note(HUD_QUAD, hud_start);
        return;
    }
#endif
#if defined(__vita__) || defined(SMBITA_HOST_TEST_UI_EYE)
    int eye_space = smbita_ui_quad_eye_space(gl);
#else
    int eye_space = 0;
#endif
    unsigned batch = eye_space ? 2u : 1u;
    if(gl->vertex_count && s_smbita_ui_quad_batch != batch) gx_flush_batch(gl);
    core_begin(gl,0x80,7,4);
    if(gl->vertex_count>MAX_BATCH_VERTS-4) return;
    static const float defaults[16]={0,0,0,0,0,1,1,1,1,1,-1,-1,0,0,0,0};
    float *v=gl->vertex_buffer+(size_t)gl->vertex_count*16;
    for(unsigned i=0;i<4;++i,v+=16) {
        memcpy(v,defaults,sizeof defaults);
        v[0]=position[i][0];v[1]=position[i][1];v[2]=z;
        v[10]=uv[i][0];v[11]=uv[i][1];
    }
#if defined(__vita__) || defined(SMBITA_HOST_TEST_UI_EYE)
    if (eye_space) smbita_ui_transform_quad(gl, v - 64);
#endif
    gl->vertex_count += 4;
    gl->batch_has_texcoord = 1;
    s_smbita_ui_quad_batch = batch;
#ifdef __vita__
    if(hud_start) smbita_hud_probe_note(HUD_QUAD, hud_start);
#endif
}
'''

def adapt(source,unit):
    expected={'sprite':1,'textdraw':1,'bitmap':2}[unit]
    pattern=re.compile(r'GXBegin\(0x80, 7, 4\);(?P<extra>\s*(?:zero[12] = 0\.0f;\s*)*)(?P<pairs>(?:\s*GXPosition3f32\([^;]+\);\s*GXTexCoord2f32\([^;]+\);){4})')
    def quad(match):
        positions=[v.split(',') for v in re.findall(r'GXPosition3f32\(([^;]+)\);',match['pairs'])]
        uv=[v.split(',') for v in re.findall(r'GXTexCoord2f32\(([^;]+)\);',match['pairs'])]
        if len(positions)!=4 or len(uv)!=4 or any(len(v)!=3 for v in positions) or any(len(v)!=2 for v in uv):
            raise ValueError('Review UI quad arguments')
        depths={v[2].strip() for v in positions}
        if len(depths)!=1:raise ValueError('UI quad has distinct depths')
        points=','.join('{'+','.join(v[:2])+'}' for v in positions)
        coords=','.join('{'+','.join(v)+'}' for v in uv)
        return match['extra']+'{\n        const float points[4][2]={'+points+'};\n        const float coords[4][2]={'+coords+'};\n        smbita_gx_ui_quad(points,coords,'+depths.pop()+');\n    }'
    result,count=pattern.subn(quad,source)
    if count!=expected:raise ValueError(f'Review {unit} quad boundary: {count}, expected {expected}')
    if unit=='bitmap':
        marker = '        void *imgPtr = fileData + texHdr->imageOffset;'
        if result.count(marker) != 1:
            raise ValueError('Review character-select controller texture boundary')
        result = result.replace(marker, marker + '''
        if (i == 0x32 && !strcmp(filename, "bmp/bmp_sel2.tpl") && smbita_vita_option_tiles) {
            const void *pixels = smbita_vita_option_tiles(imgPtr, texHdr->width, texHdr->height, texHdr->format);
            if (pixels) imgPtr = (void *)pixels;
        }
        /* Font 52 indexes the four player icons from this 2x2 atlas. */
        if (i == 0x3E && !strcmp(filename, "bmp/bmp_sel2.tpl") && smbita_controller_icon_tiles) {
            const void *pixels = smbita_controller_icon_tiles(texHdr->width, texHdr->height);
            if (pixels) {
                GXInitTexObj(&tpl->texObjs[i], (void *)pixels, texHdr->width, texHdr->height, 6, 0, 0, 0);
                continue;
            }
        }
''', 1)
        result = ('extern const void *smbita_controller_icon_tiles(unsigned, unsigned) __attribute__((weak));\n'
                  'extern const void *smbita_vita_option_tiles(const void *, unsigned, unsigned, unsigned) __attribute__((weak));\n'
                  + result)
        marker='    g_smth_with_projection_mtx(projParams);'
        if result.count(marker)!=1:raise ValueError('Review final orthographic UI boundary')
        result='extern void smbita_dev_menu_draw(void) __attribute__((weak));\n'+result
        result=result.replace(marker,'    if(smbita_dev_menu_draw)smbita_dev_menu_draw();\n'+marker,1)
        start, _, end = function_span(result, 'draw_ui')
        body = result[start:end]
        for call, phase, count in (
            ('g_smth_with_drawing_all_sprites(0)', 'HUD_LAYOUT', 1),
            ('g_smth_with_drawing_all_sprites(1)', 'HUD_LAYOUT', 1),
            ('g_smth_with_drawing_text_sprites()', 'HUD_LAYOUT', 1),
            ('g_draw_sprite_requests_from_buffer()', 'HUD_BUFFERED', 2),
        ):
            if body.count(call + ';') != count:
                raise ValueError('Review HUD timing boundary ' + call)
            body = body.replace(call + ';', f'SMBITA_HUD_TIME({phase}, {call});')
        result = r'''#ifdef __vita__
#include "vita_load_prof.h"
#define SMBITA_HUD_TIME(phase, call) do { \
    uint64_t started = smbita_hud_probe_clock(); \
    call; \
    if (started) smbita_hud_probe_note(phase, started); \
} while (0)
#else
#define SMBITA_HUD_TIME(phase, call) (call)
#endif
''' + result[:start] + body + result[end:]
    return 'extern void smbita_gx_ui_quad(const float [4][2],const float [4][2],float);\n'+result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(adapt(a.source.read_text(),a.source.stem))
