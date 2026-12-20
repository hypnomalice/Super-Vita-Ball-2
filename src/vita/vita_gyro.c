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

#ifdef __vita__
static float world_up_x, world_up_y, world_up_z = 1.0f;
static int world_up_valid;
static float acc_up_sign = -1.0f;
static int acc_sign_known;
static float ref_pitch;
static float ref_roll;
static float last_pitch;
#endif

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
    world_up_valid = 0;
#endif
    gyro_need_recenter = 1;
    was_playing = 0;
    prev_select = 0;
    prev_l = 0;
}

#ifdef __vita__
/* Rotate vector v by unit quaternion q: v' = q * v * conj(q). */
static void quat_rotate(float qx, float qy, float qz, float qw,
                        float vx, float vy, float vz,
                        float *ox, float *oy, float *oz)
{
    const float tx = 2.0f * (qy * vz - qz * vy);
    const float ty = 2.0f * (qz * vx - qx * vz);
    const float tz = 2.0f * (qx * vy - qy * vx);
    *ox = vx + qw * tx + (qy * tz - qz * ty);
    *oy = vy + qw * ty + (qz * tx - qx * tz);
    *oz = vz + qw * tz + (qx * ty - qy * tx);
}

/* Compute gyro-fused device-local unit UP vector (opposite of gravity).
 * Tracking gravity in deviceQuat's world frame and rotating back by conj(q)
 * gives 60 Hz zero-jitter gyro responsiveness with zero yaw drift/coupling. */
static int gyro_device_up(const SceMotionState *st, float *ux, float *uy, float *uz)
{
    float qx = st->deviceQuat.x, qy = st->deviceQuat.y;
    float qz = st->deviceQuat.z, qw = st->deviceQuat.w;
    float qlen = sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qlen <= 1e-5f) return 0;
    float inv_q = 1.0f / qlen;
    qx *= inv_q; qy *= inv_q; qz *= inv_q; qw *= inv_q;

    const float ax = st->acceleration.x, ay = st->acceleration.y, az = st->acceleration.z;
    const float alen = sqrtf(ax * ax + ay * ay + az * az);

    /* Lock the hardware sign of st->acceleration relative to basicOrientation
     * (which psp2/motion.h defines as pointing away from gravity) once. */
    if (!acc_sign_known && alen > 0.5f) {
        const float bx = st->basicOrientation.x;
        const float by = st->basicOrientation.y;
        const float bz = st->basicOrientation.z;
        if (bx * bx + by * by + bz * bz > 0.5f) {
            const float d = (ax * bx + ay * by + az * bz) / alen;
            if (fabsf(d) > 0.35f) {
                const float detected = d > 0.0f ? 1.0f : -1.0f;
                if (world_up_valid && detected != acc_up_sign) {
                    world_up_valid = 0;
                    gyro_need_recenter = 1;
                }
                acc_up_sign = detected;
                acc_sign_known = 1;
            }
        } else if (!world_up_valid && fabsf(ay + az) > 0.25f) {
            /* Normal handheld pose has screen facing up/player (+Y/+Z is up). */
            acc_up_sign = (ay + az) > 0.0f ? 1.0f : -1.0f;
        }
    }

    if (alen > 0.5f) {
        const float inv_a = acc_up_sign / alen;
        const float aux = ax * inv_a, auy = ay * inv_a, auz = az * inv_a;
        float wx, wy, wz;
        quat_rotate(qx, qy, qz, qw, aux, auy, auz, &wx, &wy, &wz);
        if (!world_up_valid) {
            world_up_x = wx;
            world_up_y = wy;
            world_up_z = wz;
            world_up_valid = 1;
        } else if (alen > 0.85f && alen < 1.15f) {
            /* Gentle complementary correction cancels any long-term gyro drift
             * while ignoring linear hand-shake accelerations. */
            const float alpha = 0.02f;
            float nx = world_up_x + alpha * (wx - world_up_x);
            float ny = world_up_y + alpha * (wy - world_up_y);
            float nz = world_up_z + alpha * (wz - world_up_z);
            float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nlen > 1e-5f) {
                world_up_x = nx / nlen;
                world_up_y = ny / nlen;
                world_up_z = nz / nlen;
            }
        }
    }

    if (!world_up_valid) return 0;

    /* Rotate world_up into current device coordinates: conj(q) * world_up * q. */
    quat_rotate(-qx, -qy, -qz, qw, world_up_x, world_up_y, world_up_z, ux, uy, uz);
    return 1;
}

static float wrap_pi(float a)
{
    const float pi = 3.14159265f;
    const float two_pi = 6.28318530f;
    while (a > pi) a -= two_pi;
    while (a < -pi) a += two_pi;
    return a;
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
        world_up_valid = 0;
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

    float ux, uy, uz;
    if (!gyro_device_up(&st, &ux, &uy, &uz)) return;

    /* Decoupled gravity-frame tilt angles (zero yaw coupling, zero pitch/roll crosstalk):
     * - Roll: dipping right edge (+X) down makes ux negative -> positive roll (+X stick).
     * - Pitch: dipping top edge (+Y) forward/down reduces atan2(uy, uz) -> positive pitch (+Y stick). */
    const float yz_len = sqrtf(uy * uy + uz * uz);
    const float roll_now = atan2f(-ux, yz_len);
    const float pitch_now = yz_len > 0.25f ? atan2f(uy, uz) : last_pitch;
    last_pitch = pitch_now;

    if (gyro_need_recenter) {
        ref_pitch = pitch_now;
        /* Allow small comfort offset on roll (clamped to +-12 deg) so slight
         * wrist tilt centers cleanly without ever calibrating sideways. */
        const float max_roll_ref = 0.2094f;
        ref_roll = roll_now;
        if (ref_roll > max_roll_ref) ref_roll = max_roll_ref;
        if (ref_roll < -max_roll_ref) ref_roll = -max_roll_ref;
        gyro_need_recenter = 0;
    }

    static const float max_tilt_rad[SMBITA_GYRO_COUNT] = {
        0.6981f, /* OFF (unused) */
        0.6981f, /* VERY LOW:  40 deg full tilt */
        0.5585f, /* LOW:       32 deg full tilt */
        0.4189f, /* MEDIUM:    24 deg full tilt */
        0.2967f, /* HIGH:      17 deg full tilt */
        0.2094f  /* VERY HIGH: 12 deg full tilt */
    };
    const float inv_max = 1.0f / max_tilt_rad[mode];
    const float roll = (roll_now - ref_roll) * inv_max;
    const float pitch = wrap_pi(ref_pitch - pitch_now) * inv_max;

    sample->lx = clamp_axis_u8(roll, 0);
    sample->ly = clamp_axis_u8(pitch, 1);
#else
    (void)sample;
    (void)dev_menu_paused;
#endif
}
