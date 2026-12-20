#include "vita_gyro.h"
#include <math.h>
#include <string.h>

#ifdef __vita__
#include <psp2/motion.h>
#endif

static int gyro_sampling;
static int gyro_engaged = 1;
static int gyro_need_recenter = 1;
static int was_playing;
static unsigned prev_select;
static unsigned prev_l;
static float ref_qx, ref_qy, ref_qz, ref_qw = 1.0f;
static float fwd_y = 1.0f, fwd_z = 0.0f;

static uint8_t clamp_axis_u8(float v, int invert)
{
    if (invert) v = -v;
    if (v < -1.0f) v = -1.0f;
    if (v > 1.0f) v = 1.0f;
    int scaled = (int)lrintf(128.0f + v * 127.0f);
    if (scaled < 0) scaled = 0;
    if (scaled > 255) scaled = 255;
    return (uint8_t)scaled;
}

void smbita_gyro_reset_center(void)
{
    gyro_need_recenter = 1;
}

int smbita_gyro_engaged(void)
{
    return gyro_sampling && gyro_engaged;
}

void smbita_gyro_shutdown(void)
{
#ifdef __vita__
    if (gyro_sampling) {
        sceMotionStopSampling();
        gyro_sampling = 0;
    }
#endif
    gyro_need_recenter = 1;
    was_playing = 0;
    prev_select = 0;
    prev_l = 0;
}

#ifdef __vita__
static void gyro_capture_reference(const SceMotionState *st)
{
    float qx = st->deviceQuat.x, qy = st->deviceQuat.y;
    float qz = st->deviceQuat.z, qw = st->deviceQuat.w;
    float qlen = sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qlen > 1e-5f) {
        float inv = 1.0f / qlen;
        ref_qx = qx * inv;
        ref_qy = qy * inv;
        ref_qz = qz * inv;
        ref_qw = qw * inv;
    } else {
        ref_qx = ref_qy = ref_qz = 0.0f;
        ref_qw = 1.0f;
    }

    /* Derive device-local horizontal forward axis from gravity at calibration
     * so tilting right-side-down steers right at any holding posture. */
    float ux = -st->acceleration.x, uy = -st->acceleration.y, uz = -st->acceleration.z;
    float bx = st->basicOrientation.x, by = st->basicOrientation.y, bz = st->basicOrientation.z;
    if (bx * bx + by * by + bz * bz > 0.25f) {
        if (ux * bx + uy * by + uz * bz < 0.0f) {
            ux = -ux;
            uy = -uy;
            uz = -uz;
        }
    }
    float fy = uz, fz = -uy;
    float flen = sqrtf(fy * fy + fz * fz);
    if (flen > 0.2f) {
        fwd_y = fy / flen;
        fwd_z = fz / flen;
    } else {
        fwd_y = 1.0f;
        fwd_z = 0.0f;
    }
    gyro_need_recenter = 0;
}
#endif

void smbita_gyro_update(SmbitaPadSample *sample, SmbitaGyroMode mode, int playing, int dev_menu_paused)
{
    if (mode == SMBITA_GYRO_OFF || mode >= SMBITA_GYRO_COUNT) {
        if (gyro_sampling) smbita_gyro_shutdown();
        was_playing = playing;
        return;
    }

#ifdef __vita__
    if (!gyro_sampling) {
        if (sceMotionStartSampling() < 0) return;
        sceMotionSetDeadband(0);
        sceMotionSetGyroBiasCorrection(1);
        sceMotionSetTiltCorrection(1);
        gyro_sampling = 1;
        gyro_engaged = 1;
        gyro_need_recenter = 1;
    }

    if (playing && !was_playing) {
        /* Auto-recenter whenever gameplay resumes or a new stage begins. */
        gyro_need_recenter = 1;
    }
    was_playing = playing;

    if (!sample || !sample->connected || !playing || dev_menu_paused) {
        prev_select = 0;
        prev_l = 0;
        return;
    }

    const unsigned raw_buttons = sample->buttons;
    const unsigned select_now = (raw_buttons & SMB_PAD_SELECT) && !(raw_buttons & SMB_PAD_START);
    const unsigned l_now = (raw_buttons & SMB_PAD_L) && !(raw_buttons & SMB_PAD_START);

    if (select_now && !prev_select) {
        gyro_engaged ^= 1;
        if (gyro_engaged) gyro_need_recenter = 1;
    }
    if (select_now) {
        /* Consume Select so toggling Stick/Gyro does not zoom the minimap. */
        sample->buttons &= ~SMB_PAD_SELECT;
    }
    prev_select = select_now;

    if (gyro_engaged) {
        if (l_now && !prev_l) {
            gyro_need_recenter = 1;
        }
        if (l_now) {
            /* Consume L while recentering gyro (L+Start dev menu stays intact). */
            sample->buttons &= ~SMB_PAD_L;
        }
    }
    prev_l = l_now;

    if (!gyro_engaged) return;

    SceMotionState st;
    memset(&st, 0, sizeof st);
    if (sceMotionGetState(&st) < 0) return;

    if (gyro_need_recenter) {
        gyro_capture_reference(&st);
    }

    /* Relative rotation q_rel = conj(q_ref) * q_cur in device local frame. */
    float cx = st.deviceQuat.x, cy = st.deviceQuat.y;
    float cz = st.deviceQuat.z, cw = st.deviceQuat.w;
    float rw =  ref_qw * cw + ref_qx * cx + ref_qy * cy + ref_qz * cz;
    float rx =  ref_qw * cx - ref_qx * cw - ref_qy * cz + ref_qz * cy;
    float ry =  ref_qw * cy + ref_qx * cz - ref_qy * cw - ref_qz * cx;
    float rz =  ref_qw * cz - ref_qx * cy + ref_qy * cx - ref_qz * cw;
    if (rw < 0.0f) {
        rw = -rw; rx = -rx; ry = -ry; rz = -rz;
    }

    float sin_half = sqrtf(rx * rx + ry * ry + rz * rz);
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
    if (sin_half > 1e-5f) {
        float angle = 2.0f * atan2f(sin_half, rw);
        float scale = angle / sin_half;
        vx = rx * scale;
        vy = ry * scale;
        vz = rz * scale;
    }

    /* Pitch forward (-vx) -> +Y stick; roll right around fwd_ref -> +X stick. */
    static const float max_tilt_rad[SMBITA_GYRO_COUNT] = {
        0.6981f, /* OFF (unused) */
        0.6981f, /* VERY LOW:  40 deg full tilt */
        0.5585f, /* LOW:       32 deg full tilt */
        0.4189f, /* MEDIUM:    24 deg full tilt */
        0.2967f, /* HIGH:      17 deg full tilt */
        0.2094f  /* VERY HIGH: 12 deg full tilt */
    };
    const float inv_max = 1.0f / max_tilt_rad[mode];
    const float roll = (vy * fwd_y + vz * fwd_z) * inv_max;
    const float pitch = (-vx) * inv_max;

    sample->lx = clamp_axis_u8(roll, 0);
    sample->ly = clamp_axis_u8(pitch, 1);
#else
    (void)sample;
    (void)dev_menu_paused;
#endif
}
