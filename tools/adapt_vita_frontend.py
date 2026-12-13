"""Use handheld input and rendering paths in the original Main Game menus."""
from pathlib import Path
import sys

from adapt_gx_state_guards import function_span


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Review Vita menu source boundary {old!r}")
    return source.replace(old, new, 1)


def pause_menu(source):
    source = replace(source, '    pc_pause_quit_row = g_related_to_pause_menu_input.itemCount++;',
                     '    pc_pause_quit_row = -1;')
    original = '''            mode_info.attempts++;
            BALL_FOREACH( ball->flags |= 0x8000000000ULL; )
            sub_mode_request = 0x30;
            g_fade_track_volume(100, 10);'''
    if source.count(original) != 2:
        raise ValueError('Review the native Retry action')
    source = source.replace(original, '            vita_retry_stage();')
    helper = '''static void vita_retry_stage(void)
{
''' + '\n'.join(line[8:] for line in original.splitlines()) + '''
}

int smbita_gameplay_input_active(void)
{
    return main_mode == 2 && sub_mode == 0x33 && !(g_some_other_flags & 0xA);
}

int smbita_menu_input_active(void)
{
    return main_mode == 0 || main_mode == 1 ||
           (main_mode == 2 && (sub_mode == 0x58 || (sub_mode == 0x33 && (g_some_other_flags & 8))));
}

int smbita_quick_retry(void)
{
    if (!smbita_gameplay_input_active() || sub_mode_request != -1 || main_mode_request != -1 ||
        (modeCtrl.gameType != 0 && modeCtrl.gameType != 2 && modeCtrl.gameType != 14)) return 0;
    vita_retry_stage();
    return 1;
}

'''
    marker = 'static inline void pause_resume(void)'
    source = replace(source, marker, helper + marker)
    a, _, b = function_span(source, 'check_pause_menu_input')
    body = source[a:b]
    body = replace(body, '    s8 prevSelection = g_related_to_pause_menu_input.selection;', '''    s8 prevSelection = g_related_to_pause_menu_input.selection;
    const int tapped = smbita_touch_ui_select(SMBITA_TOUCH_PAUSE);
    if (tapped >= 0 && tapped < g_related_to_pause_menu_input.itemCount)
        g_related_to_pause_menu_input.selection = tapped;''')
    body = replace(body, '    if ((pad_status_groups[g_related_to_pause_menu_input.padId].unk0[2].button & PAD_BUTTON_A)',
                   '    if ((tapped >= 0 && tapped < g_related_to_pause_menu_input.itemCount)\n'
                   '     || (pad_status_groups[g_related_to_pause_menu_input.padId].unk0[2].button & PAD_BUTTON_A)')
    return '#include "vita_touch_ui.h"\n' + source[:a] + body + source[b:]


def title_hud(source):
    source = replace(source, '        "PRESS START/PAUSE",', '        "PRESS START",')
    desktop_only = '#if !defined(__MWERKS__) && !defined(__vita__)\n'
    source = replace(source, '#ifndef __MWERKS__\n/* PC port: "B:Quit"',
                     desktop_only + '/* PC port: "B:Quit"')
    source = replace(source, '#ifndef __MWERKS__\n    int pcTitle =',
                     desktop_only + '    int pcTitle =')
    source = replace(source, '#ifndef __MWERKS__\n    if (pcTitle)',
                     desktop_only + '    if (pcTitle)')
    source = replace(source, 'void create_titlescreen_press_start_sprites(int arg0)',
                     '__attribute__((no_profile_instrument_function)) void create_titlescreen_press_start_sprites(int arg0)')
    a, _, b = function_span(source, 'sprite_title_disp')
    body = source[a:b]
    body = replace(body, '    req.bmpId = lbl_1_bss_1538 != 0 ? 0x11C : 0x11B;',
                   '    req.bmpId = 0x11C;')
    source = source[:a] + body + source[b:]
    a, _, b = function_span(source, 'sprite_pausemenu_disp')
    body = replace(source[a:b], '        y = sprite->y + z;\n        textdraw_set_pos(x, y);',
                   '''        y = sprite->y + z;
        if (!(g_related_to_pause_menu_input.flags & 1))
            smbita_touch_ui_area(SMBITA_TOUCH_PAUSE, i, sprite->x, y + 7.0f, 200.0f, 28.0f, -1);
        textdraw_set_pos(x, y);''')
    return '#include "vita_touch_ui.h"\n' + source[:a] + body + source[b:]


def story_select(source):
    marker = '    GXGetViewportv(vp);'
    a, _, b = function_span(source, 'fn_2_E418')
    body = source[a:b]
    last = '    GXLoadTexObj_cached(&tex, 0);'
    begin = body.index(marker)
    end = body.index(last, begin)
    body = body[:begin] + '''    /* Native GXM already returned these constant texels for unsupported
     * EFB readback. Keep the original tint, alpha and draw order. */
    const int readback_missing = smbita_gxm_readback_unavailable && smbita_gxm_readback_unavailable();
    const int solid_black = readback_missing && fmt == 4;
    /* The RGB565 fallback is always black. Its constant fragment below
     * keeps the original blend and depth behavior without sampling. */
    if (readback_missing && fmt == 1) {
        static u8 dark[32] __attribute__((aligned(32))) = { [0 ... 31] = 16 };
        GXInitTexObj(&tex, dark, 8, 4, fmt, 0, 0, 0);
    } else if (!solid_black) {
''' + ''.join('    ' + line + '\n' for line in body[begin:end].splitlines()) + '    }\n' + body[end:]
    body = replace(body, last, '    if (!solid_black) GXLoadTexObj_cached(&tex, 0);')
    body = replace(body, '    g_GXSetTevOrder_wrapper(tev, coord, 0, 0xFF);',
                   '    g_GXSetTevOrder_wrapper(tev, solid_black ? 0xFF : coord, solid_black ? 0xFF : 0, 0xFF);')
    body = replace(body, '    GXSetTevColorIn_cached(tev, 0xF, 0xE, 8, 0xF);',
                   '    GXSetTevColorIn_cached(tev, 0xF, solid_black ? 0xF : 0xE, solid_black ? 0xF : 8, 0xF);')
    body = replace(body, '    GXSetNumTexGens_cached(coord);',
                   '    GXSetNumTexGens_cached(solid_black ? 0 : coord);')
    source = source[:a] + body + source[b:]
    source = replace(source, '    ape->ape = g_load_ape_gameplay_variant0(0, 0);', '''    int lod = 0;
#if defined(__vita__)
    if (smbita_story_selector_ape_lod) lod = smbita_story_selector_ape_lod();
#endif
    ape->ape = g_load_ape_gameplay_variant0(0, lod);''')
    a, _, b = function_span(source, 'sprite_story_stage_select_disp')
    body = replace(source[a:b], '        req.y = v.y;\n        mtxa_push();',
                   '''        req.y = v.y;
        const unsigned floor = 10u - i;
        if (g_are_story_select_sprites_visible.visible && !sel->balls[floor].beaten)
            smbita_touch_ui_area(SMBITA_TOUCH_STORY, floor, req.x, req.y, 57.0f * scale, 48.0f * scale, -1);
        mtxa_push();''')
    body = replace(body, '    ball = sel->balls;', '''#if defined(__vita__)
    const SmbitaStoryDrawProbe shell_probe = smbita_story_draw_begin
        ? smbita_story_draw_begin() : (SmbitaStoryDrawProbe){0};
#endif
    ball = sel->balls;''')
    body = replace(body, '    info = &sel->apeInfo;', '''#if defined(__vita__)
    if (smbita_story_draw_end) smbita_story_draw_end("floor-balls", shell_probe);
    const SmbitaStoryDrawProbe ape_probe = smbita_story_draw_begin
        ? smbita_story_draw_begin() : (SmbitaStoryDrawProbe){0};
#endif
    info = &sel->apeInfo;''')
    body = body.replace('fn_1_4E504(mtxa, i, 0);', 'fn_1_4E504(mtxa, i, 2);')
    body = body.replace('draw_storysel_ball_clear_half(mtxa, 0);', 'draw_storysel_ball_clear_half(mtxa, 2);')
    body = replace(body, '    mtxa_from_identity();\n    GXLoadPosMtxImm(mtxa->mtxA, 0);',
                   '''#if defined(__vita__)
    if (smbita_story_draw_end) smbita_story_draw_end("ape", ape_probe);
#endif
    mtxa_from_identity();
    GXLoadPosMtxImm(mtxa->mtxA, 0);''')
    source = source[:a] + body + source[b:]
    a, brace, b = function_span(source, 'fn_2_E2E4')
    preview_body = source[brace + 1:b - 1]
    body = '''
#if defined(__vita__)
    const SmbitaStoryDrawProbe preview_probe = smbita_story_draw_begin
        ? smbita_story_draw_begin() : (SmbitaStoryDrawProbe){0};
#endif
''' + preview_body + '''#if defined(__vita__)
    if (smbita_story_draw_end) smbita_story_draw_end("preview-ball", preview_probe);
#endif
}'''
    return ('''#include "vita_touch_ui.h"
#if defined(__vita__)
#include "vita_load_prof.h"
#pragma weak smbita_story_draw_begin
#pragma weak smbita_story_draw_end
extern int smbita_story_selector_ape_lod(void) __attribute__((weak));
#endif
extern int smbita_gxm_readback_unavailable(void) __attribute__((weak));
''' + source[:brace + 1] + body + source[b:])


def story_touch_stage(source):
    a, _, b = function_span(source, 'g_handle_storymode_stageselect_state')
    body = source[a:b]
    body = replace(body, '        prevStage = stage;',
                   '''        prevStage = stage;
        int tapped = smbita_touch_ui_select(SMBITA_TOUCH_STORY);
        if (tapped >= 0 && tapped < get_world_stage_count(scen_info.world) &&
            !is_storymode_stage_beaten(scen_info.world, tapped)) stage = nextStage = tapped;
        else tapped = -1;''')
    body = replace(body, '        if (lbl_2_bss_BB8.inputDelay == 0)',
                   '        if (tapped < 0 && lbl_2_bss_BB8.inputDelay == 0)')
    body = replace(body, '        if (merged_digital_inputs[2] & 0x100)',
                   '        if (tapped >= 0 || (merged_digital_inputs[2] & 0x100))')
    return '#include "vita_touch_ui.h"\n' + source[:a] + body + source[b:]


def handheld_options(source):
    page = r'''
enum SmbitaOptionPage { VITA_OPTIONS, VITA_CHEATS, VITA_CONTROLS, VITA_DEADZONE };
enum { VITA_DEADZONE_ROW = SMBITA_OPTION_ROWS, VITA_CONTROLS_ROW, VITA_CHEATS_ROW };
static enum SmbitaOptionPage smbita_vita_page;
static unsigned smbita_vita_child_row;

static unsigned smbita_options_row_count(enum SmbitaOptionPage page)
{
    return page == VITA_CHEATS ? SMBITA_CHEAT_ROWS :
           page == VITA_CONTROLS ? SMBITA_CONTROL_ROWS :
           page == VITA_DEADZONE ? 2 : VITA_CHEATS_ROW + 1;
}

static int smbita_option_touch_menu(enum SmbitaOptionPage page)
{
    return page == VITA_CHEATS ? SMBITA_TOUCH_CHEATS :
           page == VITA_CONTROLS ? SMBITA_TOUCH_CONTROLS :
           page == VITA_DEADZONE ? SMBITA_TOUCH_DEADZONE : SMBITA_TOUCH_OPTIONS;
}

static void smbita_draw_deadzone_page(unsigned selected)
{
    const float first = 148.0f, step = 28.0f;
    const int menu = SMBITA_TOUCH_DEADZONE;
    const unsigned dz = smbita_controls_deadzone_pct();
    float rx = 0.0f, ry = 0.0f;
    int ox = 0, oy = 0;
    smbita_input_live_stick(&rx, &ry, &ox, &oy);
    float raw_r = sqrtf(rx * rx + ry * ry);
    if (raw_r > 1.0f) raw_r = 1.0f;
    const unsigned raw_pct = (unsigned)(raw_r * 100.0f + 0.5f);
    const int active = (ox != 0 || oy != 0);

    GXSetZMode_cached(1U, 7, 1U);
    set_ui_widescreen_scale_mtx(320);
    init_ui_element_sprite_with_defaults();
    set_ui_element_sprite_depth(0.11f);
    set_ui_element_sprite_pos(320.0f, 239.0f);
    set_ui_element_sprite_scale(1.8f, 2.35f);
    draw_ui_box(0x1701);

    textdraw_reset();
    fn_3_140CC(option_game_data_current_operation.timer);
    textdraw_set_scale(0.9f, 0.95f);
    textdraw_set_pos(320.0f, 110.0f);
    textdraw_printf("Stick Deadzone");

    for (unsigned row = 0; row < 2; ++row) {
        const float y = first + step * row;
        const int focused = row == selected;
        smbita_touch_ui_area(menu, row, 320.0f, y + 5.0f, 500.0f, step, 320);
        textdraw_reset();
        textdraw_set_font(3);
        textdraw_set_flags(0x80000000U);
        textdraw_set_alignment(3);
        textdraw_set_scale(0.83f, 0.9f);
        textdraw_set_mul_color(focused ? 0xFFFF40U : 0xC0C040U);
        textdraw_set_pos(137.0f, y);
        textdraw_printf("%s%s", focused ? "> " : "  ",
                        row == 0 ? "Deadzone" : "Reset Default");
        textdraw_set_pos(448.0f, y);
        if (row == 0) textdraw_printf("< %u%% >", dz);
        else textdraw_printf("%u%%", (unsigned)SMBITA_DEADZONE_DEFAULT);
    }

    char bar[25];
    const unsigned fill = (raw_pct * 20u + 50u) / 100u;
    const unsigned mark = (dz * 20u + 50u) / 100u;
    bar[0] = '[';
    for (unsigned i = 0; i < 20; ++i) {
        if (i == mark) bar[1 + i] = '|';
        else bar[1 + i] = i < fill ? '#' : '.';
    }
    bar[21] = ']';
    bar[22] = '\0';

    textdraw_reset();
    textdraw_set_font(3);
    textdraw_set_flags(0x80000000U);
    textdraw_set_alignment(4);
    textdraw_set_scale(0.72f, 0.80f);
    textdraw_set_mul_color(0xE0F0FFU);
    textdraw_set_pos(320.0f, 214.0f);
    textdraw_printf("Stick: %s   Feel: %s",
                    smbita_option_value(SMBITA_STEERING_STICK),
                    smbita_option_value(SMBITA_STICK_FEEL));
    textdraw_set_pos(320.0f, 238.0f);
    textdraw_printf("Raw: %+0.2f, %+0.2f (%u%%)  %s", rx, ry, raw_pct, bar);
    textdraw_set_mul_color(active ? 0x60FF80U : 0xFFFFFFU);
    textdraw_set_pos(320.0f, 262.0f);
    textdraw_printf("Output: %+3d, %+3d  [%s]", ox, oy, active ? "Active" : "Centered");

    textdraw_reset();
    fn_3_140CC(option_game_data_current_operation.timer);
    textdraw_set_scale(0.64f, 0.73f);
    textdraw_set_pos(320.0f, 304.0f);
    textdraw_printf("Use D-pad Left/Right to tune. Release stick to check drift.");
    textdraw_set_pos(320.0f, 343.0f);
    textdraw_printf("%s Back", smbita_controls_swap_menu() ? "Cross" : "Circle");
    smbita_touch_ui_area(menu, 2, 320.0f, 349.0f, 115.0f, 22.0f, 320);
    reset_ui_widescreen_scale_mtx();
}

static void smbita_draw_options_page(enum SmbitaOptionPage page, int nested)
{
    if (page == VITA_DEADZONE) {
        smbita_draw_deadzone_page(smbita_vita_child_row < 2 ? smbita_vita_child_row : 0);
        return;
    }
    const unsigned count = smbita_options_row_count(page);
    const float first = page == VITA_CHEATS ? 153.0f : 114.0f;
    const float step = page == VITA_CHEATS ? 34.0f : 21.0f;
    const int menu = smbita_option_touch_menu(page);
    unsigned selected = nested ? smbita_vita_child_row : option_game_data_current_operation.cursor;
    if (selected >= count) selected = 0;
    GXSetZMode_cached(1U, 7, 1U);
    set_ui_widescreen_scale_mtx(320);
    init_ui_element_sprite_with_defaults();
    set_ui_element_sprite_depth(0.11f);
    set_ui_element_sprite_pos(320.0f, 239.0f);
    set_ui_element_sprite_scale(1.8f, 2.35f);
    draw_ui_box(0x1701);
    if (page == VITA_CHEATS) {
        textdraw_reset();
        fn_3_140CC(option_game_data_current_operation.timer);
        textdraw_set_scale(0.9f, 0.95f);
        textdraw_set_pos(320.0f, 112.0f);
        textdraw_printf("Cheats");
    }
    for (unsigned row = 0; row < count; ++row) {
        const float y = first + step * row;
        const int focused = row == selected;
        const char *name = page == VITA_CHEATS ? smbita_cheat_name(row) :
            page == VITA_CONTROLS ? smbita_control_name(row) :
            row == VITA_DEADZONE_ROW ? "Stick Deadzone" :
            row == VITA_CONTROLS_ROW ? "Vita Controls" :
            row == VITA_CHEATS_ROW ? "Cheats" : smbita_option_name(row);
        const char *value = page == VITA_CHEATS ? (smbita_cheat_enabled(row) ? "On" : "Off") :
            page == VITA_CONTROLS ? smbita_control_value(row) :
            row == VITA_DEADZONE_ROW ? smbita_controls_deadzone_value() :
            row >= VITA_CONTROLS_ROW ? "Open" : smbita_option_value(row);
        smbita_touch_ui_area(menu, row, 320.0f, y + 5.0f, 500.0f, step, 320);
        textdraw_reset();
        textdraw_set_font(3);
        textdraw_set_flags(0x80000000U);
        textdraw_set_alignment(3);
        textdraw_set_scale(0.83f, 0.9f);
        textdraw_set_mul_color(focused ? 0xFFFF40U : 0xC0C040U);
        textdraw_set_pos(137.0f, y);
        textdraw_printf("%s%s", focused ? "> " : "  ", name);
        textdraw_set_pos(468.0f, y);
        textdraw_printf("%s", value);
    }
    const char *detail = page == VITA_CHEATS ? smbita_cheat_description(selected) :
        page == VITA_CONTROLS ? (selected == 0 ? "Choose the confirm button in menus." :
                       selected == count - 1 ? "Restore the default button mapping." :
                       "Choose which GameCube input this Vita button sends.") :
        selected == VITA_DEADZONE_ROW ? "Test live stick drift and tune the center deadzone." :
        selected == VITA_CONTROLS_ROW ? "Set gameplay button mapping and menu confirm." :
        selected == VITA_CHEATS_ROW ? "Set optional gameplay cheats." :
        smbita_option_description(selected);
    textdraw_reset();
    fn_3_140CC(option_game_data_current_operation.timer);
    textdraw_set_scale(0.66f, 0.75f);
    textdraw_set_pos(320.0f, 314.0f);
    textdraw_printf("%s", detail);
    textdraw_set_pos(320.0f, 343.0f);
    textdraw_printf("%s Back", smbita_controls_swap_menu() ? "Cross" : "Circle");
    smbita_touch_ui_area(menu, count, 320.0f, 349.0f, 115.0f, 22.0f, 320);
    reset_ui_widescreen_scale_mtx();
}

static void smbita_tick_options_page(enum SmbitaOptionPage page, int nested)
{
    if (menuWork->unkC || menuWork->unk18) return;
    if (page == VITA_DEADZONE) {
        unsigned row = smbita_vita_child_row < 2 ? smbita_vita_child_row : 0;
        const int tapped = smbita_touch_ui_select(SMBITA_TOUCH_DEADZONE);
        const u16 edge = pad_status_groups[0].unk0[2].button;
        const u16 rep = pad_status_groups[0].unk0[4].button;
        unsigned sound = 0;
        if (tapped == 2 || (edge & PAD_BUTTON_B)) {
            smbita_vita_page = VITA_OPTIONS;
            sound = 4;
        } else if (edge & (PAD_BUTTON_UP | PAD_BUTTON_DOWN)) {
            row ^= 1u;
            sound = 2;
        } else if (row == 0 && (rep & (PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT))) {
            const int delta = (rep & PAD_BUTTON_LEFT) ? -1 : 1;
            sound = smbita_controls_deadzone_change(delta) ? 1 : 4;
        } else if (tapped == 0 || (row == 0 && (edge & PAD_BUTTON_A))) {
            row = 0;
            sound = smbita_controls_deadzone_change(1) ? 1 : 4;
        } else if (tapped == 1 || (row == 1 && (edge & PAD_BUTTON_A))) {
            row = 1;
            sound = smbita_controls_deadzone_reset() ? 1 : 4;
        }
        smbita_vita_child_row = row;
        ++option_game_data_current_operation.timer;
        if (sound) call_SoundReqID_arg_0(sound == 1 ? 0x6A : sound == 2 ? 0x6C : 0x6B);
        return;
    }
    const unsigned count = smbita_options_row_count(page);
    unsigned row = nested ? smbita_vita_child_row : option_game_data_current_operation.cursor;
    if (row >= count) row = 0;
    const int tapped = smbita_touch_ui_select(smbita_option_touch_menu(page));
    const int left = did_any_pad_press_input(0);
    const int right = did_any_pad_press_input(1);
    unsigned sound = 0;
    if (tapped == (int)count || did_any_pad_press_input(7)) {
        if (nested) smbita_vita_page = VITA_OPTIONS;
        else g_b_button_pressed_on_menu(1);
        sound = 4;
    } else if (tapped >= 0 || left || right || did_any_pad_press_input(6)) {
        if (tapped >= 0 && (unsigned)tapped < count) row = (unsigned)tapped;
        int changed;
        if (page == VITA_CHEATS) changed = smbita_cheat_change(row);
        else if (page == VITA_CONTROLS) changed = smbita_control_change(row, left ? -1 : 1);
        else if (row >= VITA_DEADZONE_ROW) {
            smbita_vita_page = row == VITA_DEADZONE_ROW ? VITA_DEADZONE :
                               row == VITA_CHEATS_ROW ? VITA_CHEATS : VITA_CONTROLS;
            smbita_vita_child_row = 0;
            changed = 1;
        } else changed = smbita_option_change(row, left ? -1 : 1);
        sound = changed ? 1 : 4;
    } else if (did_any_pad_press_input(2)) {
        row = (row + count - 1) % count;
        sound = 2;
    } else if (did_any_pad_press_input(3)) {
        row = (row + 1) % count;
        sound = 2;
    }
    if (nested) smbita_vita_child_row = row;
    else option_game_data_current_operation.cursor = row;
    ++option_game_data_current_operation.timer;
    if (sound) call_SoundReqID_arg_0(sound == 1 ? 0x6A : sound == 2 ? 0x6C : 0x6B);
}

'''
    for name, controller_tile, draw in (('fn_3_20A4C', True, True), ('fn_3_21D50', True, False),
                                       ('fn_3_201C8', False, True), ('fn_3_20698', False, False)):
        start, _, end = function_span(source, name)
        args = 'struct Sprite *sprite' if draw else 'void'
        unused = '    (void)sprite;\n' if draw else ''
        action = 'draw' if draw else 'tick'
        page_argument = 'VITA_CONTROLS, 0' if controller_tile else 'smbita_vita_page, smbita_vita_page != VITA_OPTIONS'
        source = (source[:start] + f'void {name}({args})\n{{\n' + unused +
                  f'    smbita_{action}_options_page({page_argument});\n}}' + source[end:])
    # Main Game scope: hide the Party Game tab inside Options -> Ranking.
    source = replace(source,
                     '        for (i = 0; i < sizeof(lbl_3_data_1022C) / sizeof(lbl_3_data_1022C[0]); i++) {',
                     '        for (i = 0; i < 1; i++) {')
    source = replace(source,
                     '        sprite->y = 180.0f;\n        sprite->tag = 0x5B;',
                     '        sprite->y = 198.0f;\n        sprite->tag = 0x5B;')
    source = replace(source,
                     '''        var_r31 = option_game_data_current_operation.cursor;
        if (did_any_pad_press_input(2) != 0) {
            var_r31 -= 1;
            if (var_r31 < 0) {
                var_r31 = 1;
            }
        } else if (did_any_pad_press_input(3) != 0) {
            var_r31 += 1;
            if ((u32) var_r31 >= 2U) {
                var_r31 = 0;
            }
        }''',
                     '        var_r31 = 0;')
    first = min(function_span(source, name)[0] for name in ('fn_3_20A4C', 'fn_3_201C8'))
    return '#include <math.h>\n#include "vita_controls.h"\n#include "vita_touch_ui.h"\n' + source[:first] + page + source[first:]


def menu_touch_sprites(source):
    source = replace(source,
                     's32 menu_bmp_ids[3] = { 0x170D, 0x1733, 0x170F };',
                     's32 menu_bmp_ids[3] = { 0x170D, 0x170F, 0x170F };')
    source = replace(source,
                     '        if (menuWork->currScreen == MENUSCREEN_MODE_SELECT && (s8)rootMenu->unk0[menuWork->currScreen] == 1)\n'
                     '            textdraw_printf_and_fit_to_width(390.0f, text, get_num_of_unlocked_party_games());',
                     '        if (0)\n'
                     '            textdraw_printf_and_fit_to_width(390.0f, text, get_num_of_unlocked_party_games());')
    source = replace(source,
                     '         || (menuWork->currScreen == MENUSCREEN_MODE_SELECT && (s8)rootMenu->unk0[menuWork->currScreen] == 2))',
                     '         || (menuWork->currScreen == MENUSCREEN_MODE_SELECT && (s8)rootMenu->unk0[menuWork->currScreen] == 1))')
    source = replace(source,
                     '#ifndef __MWERKS__\n    /* PC port: "X:Quit" (Quit to Desktop, sel_ngc.c) in this row on Mode Select */',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n    /* PC port: "X:Quit" (Quit to Desktop, sel_ngc.c) in this row on Mode Select */')
    source = replace(source,
                     '#ifndef __MWERKS__\n    if (menuWork->currScreen == MENUSCREEN_MODE_SELECT)\n        labels[0][(s8)g_language_id] = (char *)pc_quit_short_label();',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n    if (menuWork->currScreen == MENUSCREEN_MODE_SELECT)\n        labels[0][(s8)g_language_id] = (char *)pc_quit_short_label();')
    a, _, b = function_span(source, 'sprite_menu_basic_disp')
    body = source[a:b]
    marker = '    saved = req;'
    body = replace(body, marker, '''    if (screen == menuWork->currScreen && sprite->tag < 0x49 &&
        item >= 0 && item <= screenInfo->entry_count && req.opacity >= 0.95f)
        smbita_touch_ui_area(screen, item, req.x, req.y, req.scaleX * g_get_bmp_width(req.bmpId),
                             req.scaleY * g_get_bmp_height(req.bmpId),
                             (req.flags & 0x40000) ? -1 : 320);

''' + marker)
    return '#include "vita_touch_ui.h"\n' + source[:a] + body + source[b:]


def option_labels(source):
    source = replace(source, '#ifndef __MWERKS__\n/* PC port: the Game Screen page',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n/* PC port: the Game Screen page')
    source = replace(source, '#ifndef __MWERKS__\n#undef fn_3_20618',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n#undef fn_3_20618')
    source = replace(source, '#ifndef __MWERKS__\n/* PC port: on Mode Select, X (or Esc)',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n/* PC port: on Mode Select, X (or Esc)')
    source = replace(source, '#ifndef __MWERKS__\n                if (pc_mode_select_quit_input() == 0)',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n                if (pc_mode_select_quit_input() == 0)')
    source = replace(source,
                     '''        if (are_all_party_games_unlocked() == 0) {
            if (lbl_1_bss_A5C40[0].state == 0) {
                memset(&tb, 0, sizeof(tb));
                tb.flags = 0x74;
                tb.x = 0x21C;
                tb.y = 0x6E;
                tb.rows = 1;
                tb.style = 5;
                tb.textScale = 0.5f;
                g_display_playpoint_or_gift_message_child(0, 1, &tb);
                g_some_printf_function_4(0, lbl_3_rodata_74[(s8) g_language_id], get_play_point_count());
            }
        }
        modeCtrl.courseFlags = 0;''',
                     '        (void)tb;\n        modeCtrl.courseFlags = 0;')
    a, _, b = function_span(source, 'menu_mode_select_tick')
    mbody = source[a:b]
    mbody = replace(mbody, '    if ((u32) (dip_switches & 0x10) != 0) {',
                    '''    static int vita_mode_select_trimmed;
    if (!vita_mode_select_trimmed) {
        menu_screen_list[MENUSCREEN_MODE_SELECT].entry_count = 1;
        menu_mode_select_entries[1] = menu_mode_select_entries[2];
        if ((s8) g_focused_root_menu.unk0[MENUSCREEN_MODE_SELECT] > 1)
            g_focused_root_menu.unk0[MENUSCREEN_MODE_SELECT] = 1;
        vita_mode_select_trimmed = 1;
    }
    if ((u32) (dip_switches & 0x10) != 0) {''')
    mbody = replace(mbody,
                    '''    if ((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] == 1) {
        if (are_all_party_games_unlocked() != 0) {
            g_currently_visible_menu_screen.unk38 = lbl_3_data_F28[(s8) g_language_id];
        } else if (is_able_to_unlock_party_game() != 0) {
            g_currently_visible_menu_screen.unk38 = lbl_3_data_E80[(s8) g_language_id];
        } else {
            g_currently_visible_menu_screen.unk38 = NULL;
        }
    } else {
        g_currently_visible_menu_screen.unk38 = NULL;
    }''',
                    '    g_currently_visible_menu_screen.unk38 = NULL;')
    mbody = replace(mbody,
                    '        if ((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] == 2) {\n'
                    '            g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] = g_focused_root_menu.unk60;\n'
                    '        }',
                    '        if ((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] == 1) {\n'
                    '            g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] = g_focused_root_menu.unk60;\n'
                    '        }')
    mbody = replace(mbody,
                    '''        if (((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] != 1) && (are_all_party_games_unlocked() == 0)) {
            if (lbl_1_bss_A5C40[0].state == 0) {
                memset(&tb, 0, sizeof(tb));
                tb.flags = 0x74;
                tb.x = 0x21C;
                tb.y = 0x6E;
                tb.rows = 1;
                tb.style = 5;
                tb.textScale = 0.5f;
                g_display_playpoint_or_gift_message_child(0, 1, &tb);
                g_some_printf_function_4(0, lbl_3_rodata_74[(s8) g_language_id], get_play_point_count());
            }
        }
        if (((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] == 2) && ((u8) storymode_save_files[795] != 0)) {''',
                    '        (void)tb;\n'
                    '        if (((s8) g_focused_root_menu.unk0[(s8) g_currently_visible_menu_screen.currScreen] == 1) && ((u8) storymode_save_files[795] != 0)) {')
    mbody = replace(mbody,
                    '''        case 1:
            call_SoundReqID_arg_0(0x21B);
            g_focused_root_menu.unk60 = 1U;
            return;
        case 2:
            call_SoundReqID_arg_0(0x394);
            break;''',
                    '''        case 1:
            call_SoundReqID_arg_0(0x394);
            break;''')
    source = source[:a] + mbody + source[b:]
    a, _, b = function_span(source, 'fn_3_32E0')
    body = source[a:b]
    marker = '    var_r25 = 1;'
    body = replace(body, marker, '''    int tapped = -1;
    if (g_currently_visible_menu_screen.unkC == 0 && g_currently_visible_menu_screen.unk18 == 0 &&
        !(temp_r26->bitflag & 8)) {
        tapped = smbita_touch_ui_select(g_currently_visible_menu_screen.currScreen);
        if (tapped >= 0 && tapped <= var_r0) *temp_r31 = tapped;
        else tapped = -1;
    }
''' + marker)
    body = replace(body, 'if ((did_any_pad_press_input(6U) != 0) &&',
                   'if ((tapped >= 0 || did_any_pad_press_input(6U) != 0) &&')
    source = source[:a] + body + source[b:]
    _, brace, _ = function_span(source, 'menu_option_tick')
    return '#include "vita_touch_ui.h"\n' + source[:brace + 1] + '''
    static char title[] = "Vita Options";
    static char description[] = "Set Vita touch, shortcuts, deadzone and steering.";
    static int set;
    if (!set) {
        for (unsigned lang = 0; lang < 6; ++lang) {
            menu_option_entries[6].name[lang] = title;
            menu_option_entries[6].description[lang] = description;
            lbl_3_data_C568[22][lang] = title;
        }
        set = 1;
    }
''' + source[brace + 1:]

def memcard_video(source):
    source = replace(source, '    modeCtrl.wideMode = storymode_save_files[0x319];',
                     '    modeCtrl.wideMode = 1;')
    return replace(source, '    set_render_mode(modeCtrl.wideMode);',
                   '    /* Startup already selected the Vita render mode. */')


if __name__ == '__main__':
    source, output = map(Path, sys.argv[1:])
    transforms = {'pause_menu.c': pause_menu, 'hud.c': title_hud, 'scen_disp.c': story_select,
                  'scen_stage.c': story_touch_stage,
                  'sel_ngc_option.c': handheld_options, 'sel_ngc.c': option_labels,
                  'sel_ngc_sprite.c': menu_touch_sprites,
                  'memcard_mkb2.c': memcard_video}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(transforms[source.name](source.read_text()))
