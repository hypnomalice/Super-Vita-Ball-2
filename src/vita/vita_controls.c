#include "vita_controls.h"
#include "vita_config.h"
#ifdef SMBITA_USE_GXM
#include "vita_cheats.h"
#endif
#include <stdio.h>
#include <string.h>

enum { MAPPED_BUTTONS = 7, MAP_FIRST_ROW = 1, RESET_ROW = 8 };
static const unsigned masks[MAPPED_BUTTONS] = {SMB_PAD_CROSS, SMB_PAD_CIRCLE, SMB_PAD_SQUARE,
    SMB_PAD_TRIANGLE, SMB_PAD_L, SMB_PAD_R, SMB_PAD_SELECT};
static const char *const action_names[MAPPED_BUTTONS] = {"A / Confirm", "B / Back", "X", "Y", "L", "R", "Z"};
static const char *const labels[SMBITA_CONTROL_ROWS] = {"Menu Confirm",
    "Play Cross", "Play Circle", "Play Square", "Play Triangle", "Play L", "Play R", "Play Select", "Reset Controls"};
static const char *const option_names[SMBITA_OPTION_ROWS] = {
    "Enable Touchscreen", "Enable Back Touchscreen", "Enable Quick Restart on R",
    "Enable Dev Menu on L+Start", "Swap Joysticks", "Stick Feel",
    "Gyro Steering", "Performance Mode"
};
static const char *const stick_feel_names[SMBITA_FEEL_COUNT] = {"Vita", "Vita Soft", "GC 1:1"};
static const char *const gyro_mode_names[SMBITA_GYRO_COUNT] = {
    "Off", "Very Low", "Low", "Medium", "High", "Very High"
};
static const char *const option_descriptions[SMBITA_OPTION_ROWS] = {
    "Steer the ball by dragging on the front screen.",
    "Steer the ball by dragging on the rear touchpad.",
    "Tap R during play to restart the current stage.",
    "Press L + Start to open the developer stage picker.",
    "Choose which analog stick steers the ball.",
    "Vita softens small inputs. GC 1:1 uses a linear curve.",
    "Tilt to steer. Select swaps Stick/Gyro, L recenters.",
    "Trims far props, decorative effects and minimap rate for 60 FPS."
};
static const char *const cheat_names[SMBITA_CHEAT_ROWS] = {
    "99 Lives", "99 Continues", "Moonjump on Square", "Gameplay Save State",
};
static const char *const cheat_descriptions[SMBITA_CHEAT_ROWS] = {
    "Start with 99 lives in modes that count lives.",
    "Start a Challenge run with 99 continues.",
    "Press Square to jump during single-player play.",
    "During play, press D-pad Left to save and Right to restore.",
};
static struct {
    unsigned options[SMBITA_STICK_FEEL];
    unsigned stick_feel;
    unsigned gyro_mode;
    unsigned perf_mode;
    unsigned deadzone_pct;
    unsigned swap, map[MAPPED_BUTTONS];
    unsigned cheats;
} config = {
    {0, 0, 0, 1, 0},
    SMBITA_FEEL_VITA,
    SMBITA_GYRO_OFF,
    0,
    SMBITA_DEADZONE_DEFAULT,
    0,
    {0, 1, 2, 3, 4, 5, 6},
    0
};

int smbita_quick_retry(void);
int smbita_dev_menu_paused(void) __attribute__((weak));

void smbita_controls_load(void)
{
    FILE *file = fopen(SMBITA_DATA_DIR "/controls.txt", "r");
    if (!file) return;
    unsigned options[SMBITA_STICK_FEEL] = {0}, swap, map[MAPPED_BUTTONS], seen = 0;
    unsigned stick_feel = SMBITA_FEEL_VITA;
    unsigned gyro_mode = SMBITA_GYRO_OFF;
    unsigned perf_mode = 0;
    unsigned deadzone_pct = SMBITA_DEADZONE_DEFAULT;
    unsigned cheats = 0;
    unsigned version, legacy_picker;
    int valid = fscanf(file, "SMBITA%u", &version) == 1;
    if (valid && version == 1) {
        valid = fscanf(file, "%u %u %u", &options[SMBITA_RESTART_R], &legacy_picker, &swap) == 3 &&
                options[SMBITA_RESTART_R] <= 1 && legacy_picker <= 2 && swap <= 1;
        if (valid) {
            /* A new single-button shortcut requires a fresh opt-in. */
            options[SMBITA_RESTART_R] = 0;
            options[SMBITA_DEV_MENU] = legacy_picker != 0;
        }
    } else if (valid && version >= 2 && version <= 6) {
        valid = fscanf(file, "%u", &swap) == 1 && swap <= 1;
        for (unsigned i = 0; valid && i < SMBITA_STICK_FEEL; ++i)
            valid = fscanf(file, "%u", &options[i]) == 1 && options[i] <= 1;
        if (valid && version >= 3)
            valid = fscanf(file, "%u", &stick_feel) == 1 && stick_feel < SMBITA_FEEL_COUNT;
    } else {
        valid = 0;
    }
    for (unsigned i = 0; valid && i < MAPPED_BUTTONS; ++i) {
        valid = fscanf(file, "%u", &map[i]) == 1 && map[i] < MAPPED_BUTTONS && !(seen & (1u << map[i]));
        if (valid) seen |= 1u << map[i];
    }
    if (valid && version >= 4)
        valid = fscanf(file, "%u", &cheats) == 1 && cheats < (1u << SMBITA_CHEAT_ROWS);
    if (valid && version >= 5)
        valid = fscanf(file, "%u", &deadzone_pct) == 1 && deadzone_pct <= SMBITA_DEADZONE_MAX;
    if (valid && version >= 6)
        valid = fscanf(file, "%u %u", &gyro_mode, &perf_mode) == 2 &&
                gyro_mode < SMBITA_GYRO_COUNT && perf_mode <= 1;
    fclose(file);
    if (valid) {
        memcpy(config.options, options, sizeof options);
        config.stick_feel = stick_feel;
        config.gyro_mode = gyro_mode;
        config.perf_mode = perf_mode;
        config.deadzone_pct = deadzone_pct;
        config.swap = swap;
        config.cheats = cheats;
        memcpy(config.map, map, sizeof map);
    }
}

static int save_controls(void)
{
    static const char temporary[] = SMBITA_DATA_DIR "/controls.new";
    static const char destination[] = SMBITA_DATA_DIR "/controls.txt";
    FILE *file = fopen(temporary, "w");
    if (!file) return 0;
    int ok = fprintf(file, "SMBITA6 %u", config.swap) > 0;
    for (unsigned i = 0; ok && i < SMBITA_STICK_FEEL; ++i)
        ok = fprintf(file, " %u", config.options[i]) > 0;
    if (ok) ok = fprintf(file, " %u", config.stick_feel) > 0;
    for (unsigned i = 0; ok && i < MAPPED_BUTTONS; ++i)
        ok = fprintf(file, " %u", config.map[i]) > 0;
    if (ok) ok = fprintf(file, " %u %u %u %u", config.cheats, config.deadzone_pct,
                         config.gyro_mode, config.perf_mode) > 0;
    if (ok) ok = fputc('\n', file) != EOF;
    if (fclose(file) != 0) ok = 0;
    return ok && rename(temporary, destination) == 0;
}

const char *smbita_control_name(unsigned row) { return row < SMBITA_CONTROL_ROWS ? labels[row] : ""; }

const char *smbita_control_value(unsigned row)
{
    if (row == 0) return config.swap ? "Circle" : "Cross";
    if (row < RESET_ROW) return action_names[config.map[row - MAP_FIRST_ROW]];
    return "";
}

int smbita_control_change(unsigned row, int direction)
{
    if (row >= SMBITA_CONTROL_ROWS) return 0;
    const __typeof__(config) previous = config;
    if (row == 0) config.swap ^= 1;
    else if (row == RESET_ROW) {
        config.swap = 0;
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i) config.map[i] = i;
    } else {
        const unsigned button = row - MAP_FIRST_ROW;
        const unsigned old = config.map[button];
        const unsigned next = (old + (direction < 0 ? MAPPED_BUTTONS - 1u : 1u)) % MAPPED_BUTTONS;
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i)
            if (config.map[i] == next) { config.map[i] = old; break; }
        config.map[button] = next;
    }
    if (save_controls()) return 1;
    config = previous;
    return 0;
}

const char *smbita_option_name(unsigned row) { return row < SMBITA_OPTION_ROWS ? option_names[row] : ""; }
const char *smbita_option_description(unsigned row)
{
    if (row == SMBITA_FRONT_TOUCH && !smbita_option_enabled(SMBITA_FRONT_TOUCH))
        return "Menu taps stay enabled. Turn this on to steer during play.";
    if (row == SMBITA_STICK_FEEL && config.stick_feel == SMBITA_FEEL_VITA_SOFT)
        return "Gentler near the centre, with full tilt at the rim.";
    if (row == SMBITA_STICK_FEEL && config.stick_feel == SMBITA_FEEL_GC)
        return "Uses the original linear GameCube stick mapping.";
    if (row == SMBITA_GYRO_MODE && config.gyro_mode == SMBITA_GYRO_OFF)
        return "Off. Enable to tilt-steer (Select swaps Stick/Gyro, L recenters).";
    return row < SMBITA_OPTION_ROWS ? option_descriptions[row] : "";
}

const char *smbita_cheat_name(unsigned row) { return row < SMBITA_CHEAT_ROWS ? cheat_names[row] : ""; }
const char *smbita_cheat_description(unsigned row) { return row < SMBITA_CHEAT_ROWS ? cheat_descriptions[row] : ""; }
int smbita_cheat_enabled(enum SmbitaCheat cheat)
{
    return (unsigned)cheat < SMBITA_CHEAT_ROWS && (config.cheats & (1u << cheat)) != 0;
}

int smbita_cheat_change(unsigned row)
{
    if (row >= SMBITA_CHEAT_ROWS) return 0;
    const unsigned bit = 1u << row;
    config.cheats ^= bit;
    if (save_controls()) return 1;
    config.cheats ^= bit;
    return 0;
}

int smbita_option_enabled(enum SmbitaOption option)
{
    if (option == SMBITA_PERF_MODE) return config.perf_mode != 0;
    if (option == SMBITA_GYRO_MODE) return config.gyro_mode != SMBITA_GYRO_OFF;
    return (unsigned)option < SMBITA_STICK_FEEL && config.options[option] != 0;
}

const char *smbita_option_value(unsigned row)
{
    if (row >= SMBITA_OPTION_ROWS) return "";
    if (row == SMBITA_STICK_FEEL) return stick_feel_names[config.stick_feel];
    if (row == SMBITA_GYRO_MODE) return gyro_mode_names[config.gyro_mode];
    if (row == SMBITA_PERF_MODE) return config.perf_mode ? "On" : "Off";
    if (row == SMBITA_STEERING_STICK)
        return smbita_option_enabled(SMBITA_STEERING_STICK) ? "Right" : "Left";
    return config.options[row] ? "On" : "Off";
}

SmbitaStickFeel smbita_controls_stick_feel(void) { return (SmbitaStickFeel)config.stick_feel; }
SmbitaGyroMode smbita_controls_gyro_mode(void) { return (SmbitaGyroMode)config.gyro_mode; }

const char *smbita_pause_gyro_label(void)
{
    static const char *const pause_labels[SMBITA_GYRO_COUNT] = {
        "Gyro: Off", "Gyro: Very Low", "Gyro: Low", "Gyro: Medium", "Gyro: High", "Gyro: Very High"
    };
    return config.gyro_mode < SMBITA_GYRO_COUNT ? pause_labels[config.gyro_mode] : pause_labels[0];
}

int smbita_pause_gyro_step(int direction)
{
    if (config.gyro_mode == SMBITA_GYRO_OFF || config.gyro_mode >= SMBITA_GYRO_COUNT) return 0;
    const unsigned levels = SMBITA_GYRO_COUNT - 1u;
    const unsigned previous = config.gyro_mode;
    const unsigned idx = config.gyro_mode - 1u;
    config.gyro_mode = 1u + (idx + (direction < 0 ? levels - 1u : 1u)) % levels;
    if (save_controls()) {
        smbita_gyro_reset_center();
        return 1;
    }
    config.gyro_mode = previous;
    return 0;
}
int smbita_controls_perf_mode(void) { return (int)config.perf_mode; }
unsigned smbita_controls_deadzone_pct(void) { return config.deadzone_pct; }

const char *smbita_controls_deadzone_value(void)
{
    static char label[16];
    snprintf(label, sizeof label, "%u%%", config.deadzone_pct);
    return label;
}

int smbita_controls_deadzone_change(int delta)
{
    int next = (int)config.deadzone_pct + delta;
    if (next < 0) next = 0;
    if (next > SMBITA_DEADZONE_MAX) next = SMBITA_DEADZONE_MAX;
    if ((unsigned)next == config.deadzone_pct) return 0;
    const unsigned previous = config.deadzone_pct;
    config.deadzone_pct = (unsigned)next;
    if (save_controls()) return 1;
    config.deadzone_pct = previous;
    return 0;
}

int smbita_controls_deadzone_reset(void)
{
    if (config.deadzone_pct == SMBITA_DEADZONE_DEFAULT) return 1;
    const unsigned previous = config.deadzone_pct;
    config.deadzone_pct = SMBITA_DEADZONE_DEFAULT;
    if (save_controls()) return 1;
    config.deadzone_pct = previous;
    return 0;
}

int smbita_option_change(unsigned row, int direction)
{
    if (row >= SMBITA_OPTION_ROWS) return 0;
    unsigned *value = row == SMBITA_STICK_FEEL ? &config.stick_feel :
                      row == SMBITA_GYRO_MODE ? &config.gyro_mode :
                      row == SMBITA_PERF_MODE ? &config.perf_mode :
                      &config.options[row];
    const unsigned previous = *value;
    if (row == SMBITA_STICK_FEEL)
        *value = (*value + (direction < 0 ? SMBITA_FEEL_COUNT - 1 : 1)) % SMBITA_FEEL_COUNT;
    else if (row == SMBITA_GYRO_MODE)
        *value = (*value + (direction < 0 ? SMBITA_GYRO_COUNT - 1 : 1)) % SMBITA_GYRO_COUNT;
    else
        *value ^= 1;
    if (save_controls()) {
        if (row == SMBITA_GYRO_MODE) {
            if (config.gyro_mode == SMBITA_GYRO_OFF) smbita_gyro_shutdown();
            else smbita_gyro_reset_center();
        }
        return 1;
    }
    *value = previous;
    return 0;
}

int smbita_controls_swap_menu(void) { return (int)config.swap; }
int smbita_dev_menu_enabled(void) { return smbita_option_enabled(SMBITA_DEV_MENU); }

void smbita_controls_pad(SmbitaPadSample *sample)
{
    static unsigned retry_held, menu_swap;
    const unsigned buttons = sample->connected ? sample->buttons : 0;
#ifdef SMBITA_USE_GXM
    smbita_cheats_input(buttons);
#endif
    if (!(buttons & (SMB_PAD_CROSS | SMB_PAD_CIRCLE))) menu_swap = config.swap;
    const unsigned retry = SMB_PAD_R;
    const int playing = smbita_gameplay_input_active();
    const int dev_paused = smbita_dev_menu_paused && smbita_dev_menu_paused();
    const int chord = (buttons & retry) == retry;
    if (playing && smbita_option_enabled(SMBITA_RESTART_R) && chord && !retry_held &&
        !dev_paused && smbita_quick_retry()) {
        sample->buttons &= ~retry;
        retry_held = 1;
        return;
    }
    retry_held = chord;
    smbita_gyro_update(sample, (SmbitaGyroMode)config.gyro_mode, playing, dev_paused);
    const unsigned effective_buttons = sample->connected ? sample->buttons : 0;
    if (playing) {
        if (!smbita_gyro_engaged() && smbita_option_enabled(SMBITA_STEERING_STICK)) {
            const uint8_t lx = sample->lx, ly = sample->ly;
            sample->lx = sample->rx;
            sample->ly = sample->ry;
            sample->rx = lx;
            sample->ry = ly;
        }
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i) sample->buttons &= ~masks[i];
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i)
            if (effective_buttons & masks[i]) sample->buttons |= masks[config.map[i]];
    } else if (menu_swap) {
        sample->buttons &= ~(SMB_PAD_CROSS | SMB_PAD_CIRCLE);
        if (effective_buttons & SMB_PAD_CROSS) sample->buttons |= SMB_PAD_CIRCLE;
        if (effective_buttons & SMB_PAD_CIRCLE) sample->buttons |= SMB_PAD_CROSS;
    }
}
