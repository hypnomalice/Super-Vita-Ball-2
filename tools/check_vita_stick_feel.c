#include "vita_input.h"
#include "gc_stick.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void tilt(SmbitaStickFeel feel, float x, float y, int8_t *tx, int8_t *ty)
{
    smbita_map_steering_stick(feel, x, y, tx, ty);
    gcs_game_stick(tx, ty, gcs_game_main_gate);
}

int main(void)
{
    static const int directions[8][2] = {
        {1, 0}, {1, 1}, {0, 1}, {-1, 1},
        {-1, 0}, {-1, -1}, {0, -1}, {1, -1}
    };
    input_init();
    for (unsigned d = 0; d < 8; ++d) {
        const int x_sign = directions[d][0], y_sign = directions[d][1];
        const float norm = sqrtf((float)(x_sign*x_sign + y_sign*y_sign));
        const float x = x_sign / norm, y = y_sign / norm;
        int magnitude[SMBITA_FEEL_COUNT];
        for (unsigned feel = 0; feel < SMBITA_FEEL_COUNT; ++feel) {
            int8_t tx, ty;
            tilt(feel, 0, 0, &tx, &ty);
            assert(tx == 0 && ty == 0);
            tilt(feel, x * 0.049f, y * 0.049f, &tx, &ty);
            assert(tx == 0 && ty == 0);
            if (feel != SMBITA_FEEL_GC) {
                tilt(feel, x * 0.079f, y * 0.079f, &tx, &ty);
                assert(tx == 0 && ty == 0);
            }
            tilt(feel, x, y, &tx, &ty);
            assert(tx == x_sign * 60 && ty == y_sign * 60);
            tilt(feel, x * 0.95f, y * 0.95f, &tx, &ty);
            assert(tx == x_sign * 60 && ty == y_sign * 60);
            tilt(feel, x * 0.50f, y * 0.50f, &tx, &ty);
            magnitude[feel] = abs(tx) + abs(ty);
        }
        assert(magnitude[SMBITA_FEEL_VITA_SOFT] < magnitude[SMBITA_FEEL_VITA]);
        assert(magnitude[SMBITA_FEEL_VITA] < magnitude[SMBITA_FEEL_GC]);
    }
    puts("All three profiles hit full tilt in eight directions, with distinct mid-stick response.");
    return 0;
}
