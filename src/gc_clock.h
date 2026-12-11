#ifndef SMBITA_GC_CLOCK_H
#define SMBITA_GC_CLOCK_H
#include <stdint.h>
typedef struct {
    int32_t sec,min,hour,mday,mon,year,wday,yday,msec,usec;
} SmbitaCalendar;
uint64_t smbita_gc_ticks_from_us(uint64_t us);
uint32_t OSGetTick(void);
int64_t OSGetTime(void);
void OSTicksToCalendarTime(int64_t ticks,void *calendar);
#endif
