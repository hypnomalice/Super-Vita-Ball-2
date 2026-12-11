#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pc_settings.h"
#include "mode.h"

/* Vita defaults for PcSettings (720x408 native 16:9, 60 FPS, PlayStation prompts). */
PcSettings g_pcs = {
    .width = 640, .height = 368, .display_mode = PCS_FULLSCREEN,
    .vsync = 0, .msaa = 0, .aspect = PCS_ASPECT_AUTO,
    .volume = 100, .button_style = 2, .renderer = PCS_RENDERER_GL,
    .language = PCS_LANG_EN, .fps = 60,
};
int g_pcs_vsync_on = 0;
int pcs_active_locale(void) { return 0; }
int pcs_effective_fps(void) { return 60; }
void pcs_save(void) {}
void pcs_debug_set_fps(int fps) { (void)fps; }
int pc_game_wide_mode(void) { return modeCtrl.wideMode; }
void pc_game_set_wide_mode(int wide) { modeCtrl.wideMode = wide ? 1 : 0; }

/*
 * Vita-side replacements for desktop-only smb2-pc UI/HFR hooks when linking
 * Main Game (_prolog). Party games, desktop updater, file dialogs, and
 * 120-240 Hz HFR interpolation are intentionally excluded on Vita.
 */

/* Desktop CLI args (unused on Vita). */
const char *g_button_style_arg = NULL;
int g_dump_from_arg = -1;

/* Desktop settings/updater/file-dialog UI (not used on Vita). */
bool pc_file_dialog_open_save(char *out, size_t cap) { (void)out; (void)cap; return false; }
bool pc_file_dialog_save_gci(const char *def, char *out, size_t cap) { (void)def; (void)out; (void)cap; return false; }
void pc_open_folder(const char *path) { (void)path; }
int pc_input_esc_pressed(void) { return 0; }
int pc_update_should_prompt(void) { return 0; }
void pc_update_notes_request(void) {}
void pc_update_poll(void) {}
int pc_update_ui_run_requested(void) { return 0; }
void pc_settings_overlay_run(void) {}
int pc_settings_overlay_take_request(void) { return 0; }
void pc_stick_screen_run(int captured) { (void)captured; }
int pc_stick_screen_take_request(void) { return 0; }
void *pc_screen_page_create(void) { return NULL; }
void pc_screen_page_destroy(void *p) { (void)p; }
int pc_screen_page_tick(void *p) { (void)p; return 0; }
int pc_stage_hook_needs_shared_heap(void) { return 0; }

/* Locked 60 FPS on Vita: HFR subframe interpolation is disabled. */
int g_hfr_first_n = 0;
double g_hfr_first_ms_acc = 0.0;
void hfr_degrade(void) {}
void hfr_display_timing(double *a, double *b) { if (a) *a = 1000.0 / 60.0; if (b) *b = 0.0; }
double hfr_present_done_est_ms(void) { return 0.0; }
uint64_t hfr_present_id(void) { return 0; }
double hfr_present_interval(void) { return 1000.0 / 60.0; }
void hfr_present_queue(void) {}
bool platform_present_subframe(void) { return false; }
bool platform_dump_due_next(void) { return false; }

/* Party-game hooks referenced by shared decomp tables / rend_efc_mirror.c
 * (never called because Party Games are disabled in dvd_shim.c). */
int pc_boat_player_unk478 = 0;
int lbl_14_bss_B4 = 0;
void fn_14_469C(void) {}
void fn_14_13AB0(void) {}
void fn_5_16438(void) {}
void item_debug_dogfight(void) {}
void item_debug_pilot(void) {}
void item_dogfight_coli(void) {}
void item_dogfight_dest(void) {}
void item_dogfight_disp(void) {}
void item_dogfight_init(void) {}
void item_dogfight_replay_init(void) {}
void item_dogfight_tick(void) {}
void item_pilot_coli(void) {}
void item_pilot_dest(void) {}
void item_pilot_disp(void) {}
void item_pilot_init(void) {}
void item_pilot_replay_init(void) {}
void item_pilot_tick(void) {}
