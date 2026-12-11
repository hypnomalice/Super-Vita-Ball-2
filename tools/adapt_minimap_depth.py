#!/usr/bin/env python3
"""Keep the two native-resolution minimap depth clears self-contained."""
import argparse
from pathlib import Path

PRELUDE = 'static unsigned s_smbita_minimap_depth_mask;\n'
CORE = r'''
/* These scopes contain only the original ZERO/ONE, ALWAYS-depth clear quads.
 * Flush before each boundary so neither surrounding geometry nor its alpha
 * test can leak across. Restore the entire incoming compare state afterwards.
 * Only the near clear opts into the existing near/far clamp shader variant. */
void smbita_gx_minimap_depth_mask(int mode) {
    static int saved[6];
    GxCore *gl=g_core;
    if(!gl) return;
    if(mode==1 || mode==2) {
        if(s_smbita_minimap_depth_mask) return;
        gx_flush_pending(gl);
        saved[0]=gl->current_alpha_compare; saved[1]=gl->current_alpha_comp0;
        saved[2]=gl->current_alpha_ref0; saved[3]=gl->current_alpha_op;
        saved[4]=gl->current_alpha_comp1; saved[5]=gl->current_alpha_ref1;
        gl->current_alpha_compare=1; gl->current_alpha_comp0=7;
        gl->current_alpha_ref0=0; gl->current_alpha_op=0;
        gl->current_alpha_comp1=7; gl->current_alpha_ref1=0;
        s_smbita_minimap_depth_mask=(unsigned)mode;
    } else if(s_smbita_minimap_depth_mask) {
        gx_flush_pending(gl);
        s_smbita_minimap_depth_mask=0;
        gl->current_alpha_compare=saved[0]; gl->current_alpha_comp0=saved[1];
        gl->current_alpha_ref0=saved[2]; gl->current_alpha_op=saved[3];
        gl->current_alpha_comp1=saved[4]; gl->current_alpha_ref1=saved[5];
    }
}
'''

def adapt_depth_scopes(source):
    calls = [
        'DRAW_DEPTH_QUAD(0.00024056263f, -0.1f, x1, y1, x2, y2, z);',
        'DRAW_DEPTH_QUAD(48.11012f, -19999.0f, offsetX, offsetY, opacity, scale, bubble);',
    ]
    for mode, call in enumerate(calls, 1):
        if source.count(call) != 1:
            raise ValueError('Review minimap depth-clear boundary: '+call)
        source=source.replace(call, f'smbita_gx_minimap_depth_mask({mode});\n        '+call+
                              '\n        smbita_gx_minimap_depth_mask(0);', 1)
    return source


def adapt_game(source):
    source = adapt_depth_scopes(source)
    anchors = {
        '        C_MTXPerspective(screenProj,': '''        int cache = 0;
        if (smbita_gxm_minimap_cache_route) {
            cache = smbita_gxm_minimap_cache_route(left, top, right, bottom,
                lbl_1_data_502E0.zoom, lbl_1_data_502E0.size == 320 && lbl_1_data_502E0.bubble == 0.0f);
            if (!cache && smbita_gxm_world_end) smbita_gxm_world_end();
        }
        C_MTXPerspective(screenProj,''',
        '        aspectScale = modeCtrl.wideMode ? 1.3333333f : 1.0f;\n        {':
            '        aspectScale = modeCtrl.wideMode ? 1.3333333f : 1.0f;\n        if (cache != 2) {',
        '        if (minigameGma != NULL)':
            '        if (cache != 2 && minigameGma != NULL)',
        '        params.unk40 = params.x;\n        draw_sprite_draw_request(&params);':
            '        params.unk40 = params.x;\n        if (!cache) draw_sprite_draw_request(&params);',
        '        if (state == 2 || state == 4)':'        if (cache != 2 && (state == 2 || state == 4))',
        '        if (lbl_1_data_502E0.items > 0.0f && events[EVENT_ITEM].state == 2)':
            '        if (cache != 2 && lbl_1_data_502E0.items > 0.0f && events[EVENT_ITEM].state == 2)',
        '        if (events[EVENT_STOBJ].state == 2)':'        if (cache != 2 && events[EVENT_STOBJ].state == 2)',
        '        if (lbl_1_data_502E0.size == 320)\n        {': '''        if (cache == 1) {
            ord_tbl_draw_nodes();
            smbita_gxm_minimap_cache_finish();
        }
        if (cache) draw_sprite_draw_request(&params);
        if (lbl_1_data_502E0.size == 320)
        {
            if (cache) avdisp_set_z_mode(1, 7, 0);''',
        '        ord_tbl_draw_nodes();\n        g_something_with_GXSetProjectionv(screenProj, 0);':
            '        ord_tbl_draw_nodes();\n        if (cache) avdisp_set_z_mode(1, 3, 1);\n        g_something_with_GXSetProjectionv(screenProj, 0);',
    }
    for old, new in anchors.items():
        if source.count(old) != 1:
            raise ValueError('Review textured minimap cache boundary: ' + old)
        source = source.replace(old, new, 1)
    return '''extern void smbita_gx_minimap_depth_mask(int);
extern int smbita_gxm_minimap_cache_route(int, int, int, int, int, int) __attribute__((weak));
extern void smbita_gxm_minimap_cache_finish(void) __attribute__((weak));
extern void smbita_gxm_world_end(void) __attribute__((weak));
''' + source

def adapt_core(source):
    old='        d.depth_clamp = gl->projection_type != 0;'
    if source.count(old)!=1:
        raise ValueError('Review native depth-clamp ownership boundary')
    source=source.replace(old,old[:-1]+' || s_smbita_minimap_depth_mask == 1;',1)
    return PRELUDE+source+CORE

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.write_text(adapt_game(a.source.read_text()))
