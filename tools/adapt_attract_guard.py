#!/usr/bin/env python3
"""Contain automatic attract playback until its physical GPU lockup is fixed."""
import argparse
from pathlib import Path
from adapt_gx_state_guards import function_span

def adapt(source):
    a,_,b=function_span(source,'smd_adv_first_logo_init');body=source[a:b]
    marker='    lbl_1_bss_1538 = modeCtrl.wideMode != 0;'
    assert body.count(marker)==1
    body=body.replace(marker,'''    /* Use the same native display preset before and after the save loads. */
    modeCtrl.wideMode = 1;
    set_render_mode(1);
    camera_update_aspect_ratios();
'''+marker,1)
    body=body.replace('    lbl_1_bss_153C = 0xFFC000;',
                      '    lbl_1_bss_153C = smbita_draw_boot_logo ? 0 : 0xFFC000;',1)
    body=body.replace('    g_something_with_loading_stages_on_gamestart();',
                      '    if (!SMBITA_DIRECT_PRESS_START) g_something_with_loading_stages_on_gamestart();',1)
    body=body.replace('    load_bmp_by_id(1);','''    if (!SMBITA_DIRECT_PRESS_START || !smbita_boot_logo_ready || !smbita_boot_logo_ready(1))
        load_bmp_by_id(1);''',1)
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'smd_adv_first_logo_tick');body=source[a:b]
    body=body.replace('            sub_mode_request = 7;',
                      '            sub_mode_request = SMBITA_DIRECT_PRESS_START ? 0x15 : 7;',1)
    # Keep the original AV sound request and its fade. The custom frame already
    # includes the AV art and label, so suppress those two legacy sprites.
    begin=body.index('        sprite = create_sprite();')
    end=body.index('        fade_screen_to_color(0x100, 0, 60);',begin)
    body=body[:begin]+'''        if (!smbita_boot_logo_ready || !smbita_boot_logo_ready(1)) {
'''+''.join('    '+line+'\n' for line in body[begin:end].splitlines())+'''        }
'''+body[end:]
    body=body.replace('        g_smth_with_adv_sprites_and_stage_loading(30);','''        if (SMBITA_DIRECT_PRESS_START)
            modeCtrl.submodeTimer = 30;
        else
            g_smth_with_adv_sprites_and_stage_loading(30);''',1)
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'g_maybe_draw_sega_splash')
    source=source[:a]+'''void g_maybe_draw_sega_splash(void)
{
    const unsigned card = modeCtrl.submodeTimer > 0xF0 ? 0 : 1;
    if (smbita_draw_boot_logo && smbita_draw_boot_logo(card,
             current_render_mode->fbWidth, current_render_mode->efbHeight))
        return;
    if (card == 0)
        draw_sega_splash_wrapper();
}
'''+source[b:]
    a,_,b=function_span(source,'smd_adv_title_reinit');body=source[a:b]
    body=body.replace('    g_init_some_globals_for_adv();','''    if (smbita_release_boot_logos) smbita_release_boot_logos();
    g_init_some_globals_for_adv();''',1)
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'smd_adv_demo_init');body=source[a:b]
    marker='        g_init_some_globals_for_adv();'
    assert body.count(marker)==1
    body=body.replace(marker,'''        /* Keep the original busy flags and disc-read readiness gate before
         * switching ownership to the full title initializer. */
        int destination=smbita_attract_destination(7);
        if(destination!=7) {sub_mode_request=destination;return;}
'''+marker,1)
    source=source[:a]+body+source[b:]
    a,_,b=function_span(source,'smd_adv_title_tick');body=source[a:b]
    desktop_quit='#ifndef __MWERKS__\n    /* PC port: B (or Esc)'
    assert body.count(desktop_quit)==1
    body=body.replace(desktop_quit,
                      '#if !defined(__MWERKS__) && !defined(__vita__)\n    /* PC port: B (or Esc)',1)
    marker='    if (lbl_1_bss_A5C40[0].state == 10'
    assert body.count(marker)==1
    body=body.replace(marker,'''    modeCtrl.submodeTimer=smbita_attract_title_timer(modeCtrl.submodeTimer,
        main_mode_request,sub_mode_request,modeCtrl.courseFlags);
'''+marker,1)
    return '''#include "vita_attract_policy.h"
#include "gx.h"
void set_render_mode(int);
void camera_update_aspect_ratios(void);
extern int smbita_draw_boot_logo(unsigned, unsigned, unsigned) __attribute__((weak));
extern int smbita_boot_logo_ready(unsigned) __attribute__((weak));
extern void smbita_release_boot_logos(void) __attribute__((weak));
'''+source[:a]+body+source[b:]

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('out',type=Path)
    a=p.parse_args();a.out.parent.mkdir(parents=True,exist_ok=True);a.out.write_text(adapt(a.source.read_text()))
