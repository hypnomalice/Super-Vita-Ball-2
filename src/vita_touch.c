#include "vita_controls.h"
#include "vita_dev_menu.h"

#include <psp2/touch.h>

enum { TOUCH_OFF, TOUCH_MENU, TOUCH_PLAY };

typedef struct {
    SceTouchPanelInfo panel;
    int enabled, context, tracking, id;
    int start_x, start_y, x, y;
} TouchContact;

static TouchContact panels[SCE_TOUCH_PORT_MAX_NUM];
static unsigned menu_tap;
extern int32_t main_mode, sub_mode;

static int screen_coordinate(int value, int start, int end, int extent)
{
    int position = (value - start) * extent / (end - start);
    if (position < 0) return 0;
    return position < extent ? position : extent - 1;
}

static uint8_t touch_axis(int delta)
{
    const int axis = 128 + delta * 127 / 105;
    if (axis <= 0) return 0;
    return axis < 256 ? (uint8_t)axis : 255;
}

static unsigned menu_gesture(const TouchContact *contact)
{
    const int dx = contact->x - contact->start_x;
    const int dy = contact->y - contact->start_y;
    const unsigned ax = dx < 0 ? -dx : dx;
    const unsigned ay = dy < 0 ? -dy : dy;
    if (ax < 20 && ay < 20)
        return SMB_PAD_CROSS;
    if (ax < 40 && ay < 40)
        return 0;
    if (contact->start_x < 28 && dx > 65 && ax > ay)
        return SMB_PAD_CIRCLE;
    if (ax > ay)
        return dx > 0 ? SMB_PAD_RIGHT : SMB_PAD_LEFT;
    return dy > 0 ? SMB_PAD_DOWN : SMB_PAD_UP;
}

static void touch_sample(unsigned port, int context)
{
    TouchContact *contact = &panels[port];
    if (context != contact->context) {
        contact->context = context;
        /* A finger held across a mode change must lift before it can act. */
        contact->tracking = -1;
    }
    if (context == TOUCH_OFF) {
        if (contact->enabled == 1) {
            sceTouchSetSamplingState(port, SCE_TOUCH_SAMPLING_STATE_STOP);
            contact->enabled = 0;
        }
        return;
    }
    if (!contact->enabled) {
        if (sceTouchGetPanelInfo(port, &contact->panel) < 0 ||
            contact->panel.maxAaX <= contact->panel.minAaX ||
            contact->panel.maxAaY <= contact->panel.minAaY ||
            sceTouchSetSamplingState(port, SCE_TOUCH_SAMPLING_STATE_START) < 0) {
            contact->enabled = -1;
            return;
        }
        contact->enabled = 1;
    }
    SceTouchData data;
    if (contact->enabled < 0 || sceTouchPeek(port, &data, 1) <= 0)
        return;
    if (!data.reportNum) {
        if (contact->tracking > 0 && context == TOUCH_MENU)
            menu_tap = menu_gesture(contact);
        contact->tracking = 0;
        return;
    }
    if (contact->tracking < 0) return;
    const SceTouchReport *report = &data.report[0];
    if (contact->tracking) {
        const unsigned count = data.reportNum < SCE_TOUCH_MAX_REPORT ? data.reportNum : SCE_TOUCH_MAX_REPORT;
        unsigned i = 0;
        while (i < count && data.report[i].id != contact->id) ++i;
        if (i == count) {
            if (context == TOUCH_MENU) menu_tap = menu_gesture(contact);
            contact->tracking = -1;
            return;
        }
        report = &data.report[i];
    }
    contact->x = screen_coordinate(report->x, contact->panel.minAaX, contact->panel.maxAaX, 960);
    contact->y = screen_coordinate(report->y, contact->panel.minAaY, contact->panel.maxAaY, 544);
    if (!contact->tracking) {
        contact->tracking = 1;
        contact->id = report->id;
        contact->start_x = contact->x;
        contact->start_y = contact->y;
    }
}

void smbita_controls_touch(SmbitaPadSample *sample)
{
    const int dev_menu = smbita_dev_menu_paused();
    const int playing = !dev_menu && smbita_gameplay_input_active();
    const int front = playing ? (smbita_option_enabled(SMBITA_FRONT_TOUCH) ? TOUCH_PLAY : TOUCH_OFF) :
        (dev_menu || smbita_menu_input_active() ? TOUCH_MENU : TOUCH_OFF);
    const int back = playing && smbita_option_enabled(SMBITA_BACK_TOUCH) ? TOUCH_PLAY : TOUCH_OFF;
    menu_tap = 0;
    touch_sample(SCE_TOUCH_PORT_FRONT, front);
    touch_sample(SCE_TOUCH_PORT_BACK, back);
    if (menu_tap && !sample->buttons) {
        unsigned action = menu_tap;
        if (!dev_menu && main_mode == 0 && sub_mode == 20 && action == SMB_PAD_CROSS)
            action = SMB_PAD_START;
        else if (!dev_menu && smbita_controls_swap_menu() && (action & (SMB_PAD_CROSS | SMB_PAD_CIRCLE)))
            action ^= SMB_PAD_CROSS | SMB_PAD_CIRCLE;
        sample->buttons |= action;
    }
    if (!playing) return;
    const TouchContact *contact = &panels[SCE_TOUCH_PORT_FRONT];
    if (front != TOUCH_PLAY || contact->tracking != 1)
        contact = &panels[SCE_TOUCH_PORT_BACK];
    if (contact->context != TOUCH_PLAY || contact->tracking != 1) return;
    const uint8_t x = touch_axis(contact->x - contact->start_x);
    const uint8_t y = touch_axis(contact->y - contact->start_y);
    if (smbita_option_enabled(SMBITA_STEERING_STICK)) {
        sample->rx = x;
        sample->ry = y;
    } else {
        sample->lx = x;
        sample->ly = y;
    }
}
