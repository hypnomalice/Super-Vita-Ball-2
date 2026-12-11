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
    return replace(source, marker, helper + marker)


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
    return source[:a] + body + source[b:]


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
    return 'extern int smbita_gxm_readback_unavailable(void) __attribute__((weak));\n' + source[:a] + body + source[b:]


def controller_options(source):
    if source.count('lbl_3_data_FB9C[2]') != 2:
        raise ValueError('Review the native Controller option array')
    source = source.replace('lbl_3_data_FB9C[2]', 'lbl_3_data_FB9C[3]')
    marker = 'struct ControllerOption lbl_3_data_FB9C[3] = {'
    source = replace(source, marker, '''static char *vita_controls_name[6] = {
    "Button Mapping", "Button Mapping", "Button Mapping", "Button Mapping", "Button Mapping", "Button Mapping",
};
static char *vita_controls_help[6] = {
    "Set gameplay button mappings and menu confirm.", "", "", "", "", "",
};
static unsigned vita_controls_row;
''' + marker)
    source = replace(source, '    { lbl_3_data_FA6C, lbl_3_data_FB50, 3 },',
                     '    { lbl_3_data_FA6C, lbl_3_data_FB50, 3 },\n    { vita_controls_name, vita_controls_help, 5 },')
    a, _, b = function_span(source, 'fn_3_20A4C')
    body = source[a:b]
    body = replace(body, '''        set_ui_element_sprite_pos(320.0f, 210.0f);
        set_ui_element_sprite_scale(1.0f, 1.5f);
        draw_ui_box(0x1701);
        for (i = 0, opt''', '''        set_ui_element_sprite_pos(320.0f, 226.0f);
        set_ui_element_sprite_scale(1.2f, 2.0f);
        draw_ui_box(0x1701);
        for (i = 0, opt''')
    body = replace(body, '\n    case 2:\n', '''
    case 5:
        vita_controls_draw();
        break;
    case 2:
''')
    renderer = '''static void vita_controls_draw(void)
{
    set_ui_widescreen_scale_mtx(0x140);
    init_ui_element_sprite_with_defaults();
    set_ui_element_sprite_depth(0.11f);
    set_ui_element_sprite_pos(320.0f, 242.0f);
    set_ui_element_sprite_scale(1.9f, 4.4f);
    draw_ui_box(0x1701);
    for (unsigned i = 0; i < SMBITA_CONTROL_ROWS; ++i) {
        const float y = 126.0f + 21.0f * i;
        if (i == vita_controls_row) {
            init_ui_element_sprite_with_defaults();
            set_ui_element_sprite_depth(0.08f);
            set_ui_element_sprite_pos(176.0f, y + 4.0f);
            set_ui_element_sprite_scale(20.0f / g_get_bmp_width(0x1700), 20.0f / g_get_bmp_height(0x1700));
            draw_ui_element(0x1700);
        }
        textdraw_reset();
        textdraw_set_font(3);
        textdraw_set_flags(0x80000000U);
        textdraw_set_alignment(3);
        textdraw_set_scale(0.69f, 0.77f);
        textdraw_set_mul_color(i == vita_controls_row ? 0xFFFF40U : 0xC0C040U);
        textdraw_set_pos(195.0f, y);
        textdraw_print((char *)smbita_control_name(i));
        textdraw_set_pos(355.0f, y);
        textdraw_print((char *)smbita_control_value(i));
    }
    textdraw_reset();
    fn_3_140CC(option_game_data_current_operation.timer);
    textdraw_set_scale(0.65f, 0.75f);
    textdraw_set_pos(320.0f, 376.0f);
    textdraw_printf("Left / Right  Change      %s  Back", smbita_controls_swap_menu() ? "Cross" : "Circle");
    reset_ui_widescreen_scale_mtx();
}

'''
    source = source[:a] + renderer + body + source[b:]
    a, _, b = function_span(source, 'fn_3_21D50')
    body = source[a:b]
    menu_start = body.index('\n    case 0:\n')
    menu_end = body.index('\n    case 1:\n', menu_start)
    menu = replace(body[menu_start:menu_end], '                sel = 1;', '                sel = 2;')
    menu = replace(menu, '            if ((u32) sel >= 2U) {', '            if ((u32) sel >= 3U) {')
    body = body[:menu_start] + menu + body[menu_end:]
    body = replace(body, '\n    case 1:\n', '''
    case 5:
        if (menuWork->unkC != 0 || menuWork->unk18 != 0) break;
        if (did_any_pad_press_input(7) != 0) {
            sound = 4;
            option_game_data_current_operation.state = 0;
        } else if (did_any_pad_press_input(2) != 0) {
            vita_controls_row = (vita_controls_row + SMBITA_CONTROL_ROWS - 1) % SMBITA_CONTROL_ROWS;
            sound = 2;
        } else if (did_any_pad_press_input(3) != 0) {
            vita_controls_row = (vita_controls_row + 1) % SMBITA_CONTROL_ROWS;
            sound = 2;
        } else {
            const int confirm = did_any_pad_press_input(6) != 0;
            const int left = did_any_pad_press_input(1) != 0;
            const int right = did_any_pad_press_input(0) != 0;
            if (confirm || ((left || right) && vita_controls_row != SMBITA_CONTROL_ROWS - 1))
                sound = smbita_control_change(vita_controls_row, left ? -1 : 1) ? 1 : 4;
        }
        break;
    case 1:
''')
    source = source[:a] + body + source[b:]
    a, _, b = function_span(source, 'fn_3_201C8')
    source = source[:a] + '''void fn_3_201C8(struct Sprite *sprite)
{
    (void)sprite;
    GXSetZMode_cached(1U, 7, 1U);
    set_ui_widescreen_scale_mtx(0x140);
    init_ui_element_sprite_with_defaults();
    set_ui_element_sprite_depth(0.11f);
    set_ui_element_sprite_pos(320.0f, 239.0f);
    set_ui_element_sprite_scale(1.8f, 2.35f);
    draw_ui_box(0x1701);
    for (unsigned row = 0; row < SMBITA_OPTION_ROWS; ++row) {
        const float y = 143.0f + 32.0f * row;
        const int focus = row == option_game_data_current_operation.cursor;
        textdraw_reset();
        textdraw_set_font(3);
        textdraw_set_flags(0x80000000U);
        textdraw_set_alignment(3);
        textdraw_set_scale(0.86f, 0.90f);
        textdraw_set_mul_color(focus ? 0xFFFF40U : 0xC0C040U);
        textdraw_set_pos(137.0f, y);
        textdraw_printf("%s%s", focus ? "> " : "  ", smbita_option_name(row));
        textdraw_set_pos(468.0f, y);
        textdraw_print((char *)smbita_option_value(row));
    }
    textdraw_reset();
    fn_3_140CC(option_game_data_current_operation.timer);
    textdraw_set_scale(0.65f, 0.75f);
    textdraw_set_pos(320.0f, 318.0f);
    textdraw_printf("Left / Right  Change      %s  Back", smbita_controls_swap_menu() ? "Cross" : "Circle");
    textdraw_set_pos(320.0f, 343.0f);
    textdraw_printf("Touch: swipe to move, tap to select");
    reset_ui_widescreen_scale_mtx();
}
''' + source[b:]
    a, _, b = function_span(source, 'fn_3_20698')
    source = source[:a] + '''void fn_3_20698(void)
{
    if (menuWork->unkC != 0 || menuWork->unk18 != 0) return;
    int row = option_game_data_current_operation.cursor;
    unsigned sound = 0;
    if (did_any_pad_press_input(7)) {
        g_b_button_pressed_on_menu(1);
        sound = 4;
    } else if (did_any_pad_press_input(2)) {
        row = (row + SMBITA_OPTION_ROWS - 1) % SMBITA_OPTION_ROWS;
        sound = 2;
    } else if (did_any_pad_press_input(3)) {
        row = (row + 1) % SMBITA_OPTION_ROWS;
        sound = 2;
    } else if (did_any_pad_press_input(0) || did_any_pad_press_input(1) || did_any_pad_press_input(6)) {
        sound = smbita_option_change(row) ? 1 : 4;
    }
    option_game_data_current_operation.cursor = row;
    ++option_game_data_current_operation.timer;
    if (sound) call_SoundReqID_arg_0(sound == 1 ? 0x6A : sound == 2 ? 0x6C : 0x6B);
}
''' + source[b:]
    return '#include "vita_controls.h"\n' + source


def option_labels(source):
    source = replace(source, '#ifndef __MWERKS__\n/* PC port: the Game Screen page',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n/* PC port: the Game Screen page')
    source = replace(source, '#ifndef __MWERKS__\n#undef fn_3_20618',
                     '#if !defined(__MWERKS__) && !defined(__vita__)\n#undef fn_3_20618')
    a, brace, b = function_span(source, 'menu_option_tick')
    return source[:brace + 1] + '''
    static char title[] = "Vita Options";
    static char description[] = "Set Vita touch, shortcuts and steering.";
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
                  'sel_ngc_option.c': controller_options, 'sel_ngc.c': option_labels,
                  'memcard_mkb2.c': memcard_video}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(transforms[source.name](source.read_text()))
