#include "gc_clock.h"
#include <string.h>
#include <time.h>
#include <sys/time.h>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#endif
_Static_assert(sizeof(SmbitaCalendar)==40,"GameCube calendar ABI");
enum{TICK_HZ=40500000};
uint64_t smbita_gc_ticks_from_us(uint64_t us){
    return (us/1000000)*TICK_HZ+(us%1000000)*TICK_HZ/1000000;
}
uint32_t OSGetTick(void){
#ifdef __vita__
    uint64_t us=sceKernelGetProcessTimeWide();
#else
    struct timespec value;clock_gettime(CLOCK_MONOTONIC,&value);
    uint64_t us=(uint64_t)value.tv_sec*1000000+(unsigned long)value.tv_nsec/1000;
#endif
    return (uint32_t)smbita_gc_ticks_from_us(us);
}
int64_t OSGetTime(void){
    struct timeval value;gettimeofday(&value,NULL);
    int64_t seconds=(int64_t)value.tv_sec-946684800;
    return seconds*TICK_HZ+(int64_t)value.tv_usec*TICK_HZ/1000000;
}
void OSTicksToCalendarTime(int64_t ticks,void *destination){
    SmbitaCalendar *out=destination;
    int64_t seconds=ticks/TICK_HZ,remainder=ticks%TICK_HZ;
    if(remainder<0){--seconds;remainder+=TICK_HZ;}
    time_t epoch=(time_t)(seconds+946684800);
    struct tm date;
    if(!gmtime_r(&epoch,&date)){memset(out,0,sizeof *out);return;}
    int64_t usecs=remainder*1000000/TICK_HZ;
    *out=(SmbitaCalendar){date.tm_sec,date.tm_min,date.tm_hour,date.tm_mday,date.tm_mon,
        date.tm_year+1900,date.tm_wday,date.tm_yday,(int32_t)(usecs/1000),(int32_t)(usecs%1000)};
}
