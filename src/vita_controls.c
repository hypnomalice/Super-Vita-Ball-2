#include "vita_controls.h"
#include "vita_config.h"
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
    "Enable Dev Menu on L+Start", "Swap Joysticks"
};
static struct {
    unsigned options[SMBITA_OPTION_ROWS];
    unsigned swap, map[MAPPED_BUTTONS];
} config = {{0, 0, 0, 1, 0}, 0, {0,1,2,3,4,5,6}};

int smbita_quick_retry(void);
int smbita_dev_menu_paused(void) __attribute__((weak));

void smbita_controls_load(void)
{
    FILE *file = fopen(SMBITA_DATA_DIR "/controls.txt", "r");
    if (!file) return;
    unsigned options[SMBITA_OPTION_ROWS] = {0}, swap, map[MAPPED_BUTTONS], seen = 0;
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
    } else if (valid && version == 2) {
        valid = fscanf(file, "%u", &swap) == 1 && swap <= 1;
        for (unsigned i = 0; valid && i < SMBITA_OPTION_ROWS; ++i)
            valid = fscanf(file, "%u", &options[i]) == 1 && options[i] <= 1;
    } else {
        valid = 0;
    }
    for (unsigned i = 0; valid && i < MAPPED_BUTTONS; ++i) {
        valid = fscanf(file, "%u", &map[i]) == 1 && map[i] < MAPPED_BUTTONS && !(seen & (1u << map[i]));
        if (valid) seen |= 1u << map[i];
    }
    fclose(file);
    if (valid) {
        memcpy(config.options, options, sizeof options);
        config.swap = swap;
        memcpy(config.map, map, sizeof map);
    }
}

static int save_controls(void)
{
    static const char temporary[] = SMBITA_DATA_DIR "/controls.new";
    static const char destination[] = SMBITA_DATA_DIR "/controls.txt";
    FILE *file = fopen(temporary, "w");
    if (!file) return 0;
    int ok = fprintf(file, "SMBITA2 %u", config.swap) > 0;
    for (unsigned i = 0; ok && i < SMBITA_OPTION_ROWS; ++i)
        ok = fprintf(file, " %u", config.options[i]) > 0;
    for (unsigned i = 0; ok && i < MAPPED_BUTTONS; ++i)
        ok = fprintf(file, " %u", config.map[i]) > 0;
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

int smbita_option_enabled(enum SmbitaOption option)
{
    return (unsigned)option < SMBITA_OPTION_ROWS && config.options[option] != 0;
}

const char *smbita_option_value(unsigned row)
{
    if (row >= SMBITA_OPTION_ROWS) return "";
    if (row == SMBITA_STEERING_STICK)
        return smbita_option_enabled(SMBITA_STEERING_STICK) ? "Right" : "Left";
    return config.options[row] ? "On" : "Off";
}

int smbita_option_change(unsigned row)
{
    if (row >= SMBITA_OPTION_ROWS) return 0;
    config.options[row] ^= 1;
    if (save_controls()) return 1;
    config.options[row] ^= 1;
    return 0;
}

int smbita_controls_swap_menu(void) { return (int)config.swap; }
int smbita_dev_menu_enabled(void) { return smbita_option_enabled(SMBITA_DEV_MENU); }

void smbita_controls_pad(SmbitaPadSample *sample)
{
    static unsigned retry_held, menu_swap;
    const unsigned buttons = sample->connected ? sample->buttons : 0;
    if (!(buttons & (SMB_PAD_CROSS | SMB_PAD_CIRCLE))) menu_swap = config.swap;
    const unsigned retry = SMB_PAD_R;
    const int playing = smbita_gameplay_input_active();
    const int chord = (buttons & retry) == retry;
    if (playing && smbita_option_enabled(SMBITA_RESTART_R) && chord && !retry_held &&
        (!smbita_dev_menu_paused || !smbita_dev_menu_paused()) && smbita_quick_retry()) {
        sample->buttons &= ~retry;
        retry_held = 1;
        return;
    }
    retry_held = chord;
    if (playing) {
        if (smbita_option_enabled(SMBITA_STEERING_STICK)) {
            const uint8_t lx = sample->lx, ly = sample->ly;
            sample->lx = sample->rx;
            sample->ly = sample->ry;
            sample->rx = lx;
            sample->ry = ly;
        }
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i) sample->buttons &= ~masks[i];
        for (unsigned i = 0; i < MAPPED_BUTTONS; ++i)
            if (buttons & masks[i]) sample->buttons |= masks[config.map[i]];
    } else if (menu_swap) {
        sample->buttons &= ~(SMB_PAD_CROSS | SMB_PAD_CIRCLE);
        if (buttons & SMB_PAD_CROSS) sample->buttons |= SMB_PAD_CIRCLE;
        if (buttons & SMB_PAD_CIRCLE) sample->buttons |= SMB_PAD_CROSS;
    }
}
