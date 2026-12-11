#ifndef SMBITA_VITA_PLAY_CLOCK_H
#define SMBITA_VITA_PLAY_CLOCK_H

#include <stdint.h>

typedef struct {
    uint64_t previous_us;
    int64_t credit;
    int stage;
} SmbitaPlayClock;

static inline unsigned smbita_play_clock_ticks(SmbitaPlayClock *clock, uint64_t now,
                                               int stage, int active, int permit_extra) {
    const int64_t tick = 1000000;
    if (!active || !clock->previous_us || clock->stage != stage ||
        now < clock->previous_us || now - clock->previous_us > 100000) {
        *clock = (SmbitaPlayClock){active ? now : 0, 0, stage};
        return 1;
    }
    clock->credit += (int64_t)(now - clock->previous_us) * 60;
    clock->previous_us = now;
    unsigned ticks = permit_extra && clock->credit >= 2 * tick ? 2 : 1;
    clock->credit -= ticks * tick;
    const int64_t limit = permit_extra ? tick : 2 * tick;
    if (clock->credit > limit) clock->credit = limit;
    if (clock->credit < -tick) clock->credit = -tick;
    return ticks;
}

#endif
